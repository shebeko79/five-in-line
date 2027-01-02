#include "emit.h"
#include <array>

static constexpr size_t TABLE_SIZE = (size_t)1 << 24;
static constexpr size_t SMALL_TABLE_SIZE = (size_t)1 << 20;
static constexpr int PROVE_MAX_DEPTH = 34;
static constexpr u32 PROVE_LIMIT = 300000001; // nodes

// Leaves that are longer or harder are written out move by move
static constexpr int LONG_PLIES = 17;
static constexpr u32 HARD_NODES = 100000;

// ---------------------------------------------------------------- normal form

void Symmetry::rotate(int &x, int &y) const
{
	if (type & 1)
		x = -x;
	if (type & 2)
		y = -y;
	if (type & 4)
		std::swap(x, y);
}

void Symmetry::map(int p, int &x, int &y) const
{
	x = cell_x(p);
	y = cell_y(p);
	rotate(x, y);
	x += shiftX;
	y += shiftY;
}

// Same normal form as Symmetry::normalize of the original project: smallest image, rows compared from the top as numbers, X=1 O=2
Symmetry normal_form(const Stones &stones)
{
	Symmetry best;
	std::vector<u64> bestRows;
	for (int t = 0; t < 8; t++)
	{
		// Move the image to the corner
		Symmetry s;
		s.type = t;
		Box box;
		for (const std::vector<u16> &list : stones)
			for (u16 p : list)
			{
				int x = cell_x(p);
				int y = cell_y(p);
				s.rotate(x, y);
				box.add(x, y);
			}
		s.shiftX = -box.minX;
		s.shiftY = -box.minY;

		// Two bits for each cell
		std::vector<u64> rows(box.maxY - box.minY + 1, 0);
		for (int c = 0; c < 2; c++)
			for (u16 p : stones[c])
			{
				int x;
				int y;
				s.map(p, x, y);
				rows[y] |= (u64)(c + 1) << (2 * x);
			}
		if (t == 0 || rows < bestRows)
		{
			bestRows = rows;
			best = s;
		}
	}
	return best;
}

void append_hex(std::string &s, int byte)
{
	static const char *const DIGITS = "0123456789abcdef";
	s += DIGITS[(byte >> 4) & 15];
	s += DIGITS[byte & 15];
}

std::string key_text(const Stones &stones, const Symmetry &symmetry)
{
	std::vector<std::array<int, 3>> items;
	for (int c = 0; c < 2; c++)
		for (u16 p : stones[c])
		{
			int x;
			int y;
			symmetry.map(p, x, y);
			items.push_back({x, y, c + 1});
		}
	std::sort(items.begin(), items.end());
	std::string text;
	for (const std::array<int, 3> &item : items)
		for (int v : item)
			append_hex(text, v);
	return text;
}

// ---------------------------------------------------------------- states

Emit::Emit(Pns &_pns) : pns(_pns), table(TABLE_SIZE) {}

// Proven by the threat search alone
static bool is_simple(const Node &n) { return n.kids.empty() && !n.known; }

static int stone_count(const Stones &stones) { return (int)(stones[COLOR_X].size() + stones[COLOR_O].size()); }

// X to move, the winning move is known
void Emit::write_x_line(const Stones &stones, int win)
{
	Symmetry s = normal_form(stones);
	int x;
	int y;
	s.map(win, x, y);
	std::string line = key_text(stones, s) + ";";
	append_hex(line, x);
	append_hex(line, y);
	line += TREE_WIN_HEX;
	line += ";;";
	lines[stone_count(stones)].push_back(line);
	states++;
}

// X to move, proven through the tree
void Emit::write_x_node(u32 id)
{
	const Node &n = pns.nodes[id];
	if (n.known)
	{
		reused++;
		return;
	}
	if (!done.insert(Pns::canon(n.stones)).second)
		return;
	write_x_line(n.stones, n.win);
	for (const And &a : n.kids)
		if (a.move == n.win && a.pn == 0)
		{
			write_o_state(n.stones, &a, n.win);
			return;
		}
	problems++;
}

// Searches for the win of X, X to move
Emit::Refutation Emit::prove(const Board &b, std::vector<u64> &table)
{
	static thread_local Vct search;
	search.board = b;
	search.init(COLOR_X, PROVE_MAX_DEPTH);
	Refutation r;
	r.ok = run_search(search, table.data(), table.size() - 1, PROVE_LIMIT);
	r.plies = search.plies[0];
	r.nodes = search.nodes;
	r.win = search.firstWin;
	return r;
}

// O to move after X has played `move`. Replies are leaves (a threat search refutes them) or refer to X-to-move states; `a` holds the replies refuted
// through the tree. Long threat wins are written out move by move, so that every leaf stays cheap to check.
void Emit::write_o_state(const Stones &from, const And *a, int move)
{
	Stones stones = {from[COLOR_X], from[COLOR_O]};
	if (move != NO_CELL)
		stones[COLOR_X].push_back((u16)move);
	if (!done.insert(Pns::canon(stones)).second)
		return;
	Symmetry s = normal_form(stones);
	Board b = Pns::board(stones);
	std::vector<u16> moves;
	Pns::legal(b, moves, ANY_DISTANCE);

	// Replies that have a subtree
	std::vector<const Reply *> treeReplies(moves.size(), nullptr);
	if (a)
		for (size_t i = 0; i < moves.size(); i++)
			for (const Reply &r : a->replies)
				if (r.move == moves[i] && !is_simple(pns.nodes[r.child]))
					treeReplies[i] = &r;

	// Search for the refutations of the others
	std::vector<Refutation> refutations(moves.size());
#pragma omp parallel for schedule(dynamic, 1)
	for (int i = 0; i < (int)moves.size(); i++)
		if (!treeReplies[i])
		{
			Board position = b;
			put(position, COLOR_O, moves[i]);
			refutations[i] = prove(position, table);
		}

	// Sort the replies into the parts of the line
	struct HardReply
	{
		u16 move;
		u16 win;
	};
	std::string treePart;
	std::string solvedPart;
	std::vector<u32> children;
	std::vector<HardReply> hardReplies;
	for (size_t i = 0; i < moves.size(); i++)
	{
		int x;
		int y;
		s.map(moves[i], x, y);
		if (treeReplies[i])
		{
			append_hex(treePart, x);
			append_hex(treePart, y);
			treePart += TREE_WIN_HEX;
			children.push_back(treeReplies[i]->child);
			continue;
		}

		Refutation &r = refutations[i];
		if (r.ok == OUT_WIN && (r.plies >= LONG_PLIES || r.nodes > HARD_NODES))
		{
			if (r.win == NO_CELL)
			{
				// the win came from the table, a search with an empty one finds its first move
				smallTable.assign(SMALL_TABLE_SIZE, 0);
				Board position = b;
				put(position, COLOR_O, moves[i]);
				Refutation again = prove(position, smallTable);
				if (again.ok == OUT_WIN)
					r.win = again.win;
			}
			if (r.win != NO_CELL)
			{
				append_hex(treePart, x);
				append_hex(treePart, y);
				treePart += TREE_WIN_HEX;
				hardReplies.push_back({moves[i], r.win});
				split++;
				continue;
			}
		}

		solved++;
		if (r.ok != OUT_WIN)
		{
			problems++;
			const char *reason = r.ok == OUT_LIMIT ? "budget" : "no win";
			fprintf(stderr, "emit: reply is not refuted (%s): %s +%d,%d\n", reason, key_text(stones, s).c_str(), x, y);
		}
		append_hex(solvedPart, x);
		append_hex(solvedPart, y);
		append_hex(solvedPart, r.plies + 1);
	}
	lines[stone_count(stones)].push_back(key_text(stones, s) + ";" + treePart + ";;" + solvedPart);
	states++;

	// Positions the line refers to
	for (const HardReply &h : hardReplies)
	{
		Stones next = {stones[COLOR_X], stones[COLOR_O]};
		next[COLOR_O].push_back(h.move);
		if (!done.insert(Pns::canon(next)).second)
			continue;
		write_x_line(next, h.win);
		write_o_state(next, nullptr, h.win);
	}
	for (u32 child : children)
		write_x_node(child);
}

// ---------------------------------------------------------------- files

// Positions with more stones come first
void Emit::write(const char *file)
{
	FILE *f = fopen(file, "wb");
	for (auto i = lines.rbegin(); i != lines.rend(); ++i)
		for (const std::string &line : i->second)
			fprintf(f, "%s\n", line.c_str());
	fclose(f);
	printf("dump %s: states=%zu solved replies=%zu split=%zu reused=%zu problems=%zu\n", file, states, solved, split, reused, problems);
	fflush(stdout);
}

void Emit::run(u32 root, const char *file)
{
	const Node &n = pns.nodes[root];
	bool isAndRoot = n.kids.size() == 1 && n.kids[0].move == NO_CELL;
	if (isAndRoot)
		write_o_state(n.stones, &n.kids[0], NO_CELL);
	else if (!is_simple(n))
		write_x_node(root);
	write(file);
}

// The proofs of all solved positions with few stones, to be reused by later runs when the root itself is not solved
void Emit::partial(int maxStones, const char *file)
{
	size_t count = 0;
	for (u32 i = 0; i < pns.nodes.size(); i++)
	{
		const Node &n = pns.nodes[i];
		if (n.state != S_WIN || n.known || is_simple(n))
			continue;
		bool xToMove = n.stones[COLOR_X].size() == n.stones[COLOR_O].size();
		if (xToMove && stone_count(n.stones) <= maxStones)
		{
			count++;
			write_x_node(i);
		}
	}
	printf("partial: %zu solved positions with up to %d stones\n", count, maxStones);
	write(file);
}
