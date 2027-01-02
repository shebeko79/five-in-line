// Independent checker of a dump. Plain arrays, no code shared with the solver.
//  verify <dump> [root key]            checks the X-win proof reachable from the root
//  verify -norm <dump>                 checks that all the keys are in normal form
// Environment: BUDGET=<nodes for a leaf>, REACHED=<file for the lines the proof uses>, COUNT_ONLY=1 (structure only)
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <fstream>
#include <algorithm>
#include <unordered_map>
#include <array>
#include <set>
using namespace std;

constexpr int SIZE = 48;  // of the board
constexpr int MARGIN = 5; // X never plays closer to the border
constexpr int X = 1;
constexpr int O = 2;
constexpr int TREE_WIN = 1000;
constexpr long DEFAULT_BUDGET = 20000000;
const int DX[4] = {1, 0, 1, 1};
const int DY[4] = {0, 1, 1, -1};

typedef unsigned long long u64;

struct Stone
{
	int x;
	int y;
	int c;
	bool operator<(const Stone &o) const
	{
		if (x != o.x)
			return x < o.x;
		if (y != o.y)
			return y < o.y;
		return c < o.c;
	}
};

struct Move
{
	int x;
	int y;
	int value;
};

struct Record
{
	vector<Stone> key;
	vector<Move> tree;
	vector<Move> win;
	vector<Move> fail;
};

struct Board
{
	char cells[SIZE][SIZE]; // [y][x]: 0, X or O
};

// Solved position to be confirmed by a search
struct Leaf
{
	Board board;
	int plies;
	string key;
	bool oToMove;
};

// ---------------------------------------------------------------- reading

static vector<int> unhex(const string &s)
{
	vector<int> bytes;
	for (size_t i = 0; i + 1 < s.size(); i += 2)
		bytes.push_back(stoi(s.substr(i, 2), 0, 16));
	return bytes;
}

static int to_signed(int byte)
{
	if (byte > 127)
		return byte - 256;
	return byte;
}

static vector<Stone> parse_key(const string &s)
{
	vector<int> bytes = unhex(s);
	vector<Stone> key;
	for (size_t i = 0; i < bytes.size(); i += 3)
		key.push_back({to_signed(bytes[i]), to_signed(bytes[i + 1]), bytes[i + 2]});
	return key;
}

static vector<Move> parse_tree(const string &s)
{
	vector<int> bytes = unhex(s);
	vector<Move> moves;
	for (size_t i = 0; i < bytes.size(); i += 6)
	{
		int value = (int)(bytes[i + 2] | bytes[i + 3] << 8 | bytes[i + 4] << 16 | (unsigned)bytes[i + 5] << 24);
		moves.push_back({to_signed(bytes[i]), to_signed(bytes[i + 1]), value});
	}
	return moves;
}

static vector<Move> parse_solved(const string &s)
{
	vector<int> bytes = unhex(s);
	vector<Move> moves;
	for (size_t i = 0; i < bytes.size(); i += 3)
		moves.push_back({to_signed(bytes[i]), to_signed(bytes[i + 1]), bytes[i + 2]});
	return moves;
}

static bool read_line(ifstream &f, string &line)
{
	if (!getline(f, line))
		return false;
	if (!line.empty() && line.back() == '\r')
		line.pop_back();
	return true;
}

static vector<string> split_fields(const string &line)
{
	vector<string> fields(1);
	for (char c : line)
		if (c == ';')
			fields.push_back("");
		else
			fields.back() += c;
	return fields;
}

// Normal form of a position: the smallest of the eight images
static string normal_key(const vector<Stone> &key)
{
	static constexpr int WIDTH = 40;
	vector<Stone> best;
	vector<vector<int>> bestRows;
	for (int t = 0; t < 8; t++)
	{
		vector<Stone> image = key;
		int minX = 99;
		int minY = 99;
		int maxY = -99;
		for (Stone &s : image)
		{
			if (t & 1)
				s.x = -s.x;
			if (t & 2)
				s.y = -s.y;
			if (t & 4)
				swap(s.x, s.y);
			minX = min(minX, s.x);
			minY = min(minY, s.y);
			maxY = max(maxY, s.y);
		}
		for (Stone &s : image)
		{
			s.x -= minX;
			s.y -= minY;
		}
		vector<vector<int>> rows(maxY - minY + 1, vector<int>(WIDTH, 0));
		for (const Stone &s : image)
			rows[s.y][WIDTH - 1 - s.x] = s.c; // most significant cell first
		if (t == 0 || rows < bestRows)
		{
			bestRows = rows;
			best = image;
		}
	}
	sort(best.begin(), best.end());
	string text;
	for (const Stone &s : best)
	{
		char item[8];
		snprintf(item, sizeof(item), "%02x%02x%02x", s.x & 255, s.y & 255, s.c);
		text += item;
	}
	return text;
}

// ---------------------------------------------------------------- search for the win of X

// Results for a position with X to move, 0 = none
struct MemoEntry
{
	signed char failPlies; // no win within so many plies
	signed char winPlies;  // win within so many plies
};
static u64 zobrist[SIZE][SIZE][3];
static thread_local unordered_map<u64, MemoEntry> memo;

static void init_zobrist()
{
	u64 s = 88172645463325252ull;
	for (auto &row : zobrist)
		for (auto &cell : row)
			for (u64 &v : cell)
			{
				s ^= s << 13;
				s ^= s >> 7;
				s ^= s << 17;
				v = s;
			}
}

static u64 board_hash(const Board &b)
{
	u64 h = 0;
	for (int y = 0; y < SIZE; y++)
		for (int x = 0; x < SIZE; x++)
			if (b.cells[y][x])
				h ^= zobrist[y][x][(int)b.cells[y][x]];
	return h;
}

// Window of five cells starting at (x,y): number of stones of colour c and the empty cells. false: the other colour is there too
static bool read_window(const Board &b, int x, int y, int d, int c, int &stones, int empty[5])
{
	stones = 0;
	int emptyCount = 0;
	for (int i = 0; i < 5; i++)
	{
		int wx = x + i * DX[d];
		int wy = y + i * DY[d];
		int v = b.cells[wy][wx];
		if (v == c)
			stones++;
		else if (v)
			return false;
		else
			empty[emptyCount++] = wy * SIZE + wx;
	}
	return true;
}

// For one colour: what its stones threaten
struct View
{
	vector<int> five;			 // cells completing a five
	vector<pair<int, int>> four; // (cell, completing cell) of windows with three stones
	vector<int> two;			 // cells of windows with two stones, sorted, one entry for each window
};

template <class T>
static void sort_unique(vector<T> &v)
{
	sort(v.begin(), v.end());
	v.erase(unique(v.begin(), v.end()), v.end());
}

static void look(const Board &b, int c, View &view)
{
	// Bounding box of the stones
	int minX = SIZE;
	int maxX = 0;
	int minY = SIZE;
	int maxY = 0;
	for (int y = 0; y < SIZE; y++)
		for (int x = 0; x < SIZE; x++)
			if (b.cells[y][x] == c)
			{
				minX = min(minX, x);
				maxX = max(maxX, x);
				minY = min(minY, y);
				maxY = max(maxY, y);
			}

	// All the windows that can touch it
	for (int y = max(4, minY - 4); y <= min(SIZE - 5, maxY + 4); y++)
		for (int x = max(0, minX - 4); x <= min(SIZE - 5, maxX); x++)
			for (int d = 0; d < 4; d++)
			{
				int stones;
				int empty[5];
				if (!read_window(b, x, y, d, c, stones, empty))
					continue;
				switch (stones)
				{
				case 4:
					view.five.push_back(empty[0]);
					break;
				case 3:
					view.four.push_back({empty[0], empty[1]});
					view.four.push_back({empty[1], empty[0]});
					break;
				case 2:
					for (int i = 0; i < 3; i++)
						view.two.push_back(empty[i]);
					break;
				}
			}
	sort_unique(view.five);
	sort_unique(view.four);
	sort(view.two.begin(), view.two.end());
}

// X threatens to make two fives at once: O must take the cell, one of its two completions, or make a four.
// Returns false when there is no such threat; otherwise the cells that answer all of them
static bool fork_answers(const View &x, vector<int> &answers)
{
	bool found = false;
	const vector<pair<int, int>> &four = x.four;
	size_t end = 0;
	for (size_t begin = 0; begin < four.size(); begin = end)
	{
		// Completions of one cell
		while (end < four.size() && four[end].first == four[begin].first)
			end++;
		size_t completions = end - begin;
		if (completions < 2)
			continue;
		vector<int> cells = {four[begin].first};
		if (completions == 2)
		{
			cells.push_back(four[begin].second);
			cells.push_back(four[begin + 1].second);
		}
		if (!found)
			answers = cells;
		else
		{
			vector<int> common;
			for (int p : answers)
				if (find(cells.begin(), cells.end(), p) != cells.end())
					common.push_back(p);
			answers = common;
		}
		found = true;
	}
	return found;
}

static bool x_wins(Board &b, int plies, long &budget);

// O to move; X must win within `plies`
static bool o_loses(Board &b, int plies, long &budget)
{
	View o;
	look(b, O, o);
	if (!o.five.empty())
		return false;
	View x;
	look(b, X, x);
	if (x.five.size() > 1)
		return plies >= 2;

	// Replies that could help
	vector<int> replies;
	if (x.five.size() == 1)
		replies = x.five;
	else
	{
		if (!fork_answers(x, replies) || plies < 4)
			return false;
		for (const pair<int, int> &f : o.four)
			replies.push_back(f.first);
		sort_unique(replies);
	}
	for (int p : replies)
	{
		char &target = b.cells[p / SIZE][p % SIZE];
		target = O;
		bool ok = x_wins(b, plies - 1, budget);
		target = 0;
		if (!ok)
			return false;
	}
	return true;
}

static bool search_x_win(Board &b, int plies, long &budget)
{
	if (plies < 1 || --budget < 0)
		return false;
	View x;
	look(b, X, x);
	if (!x.five.empty())
		return true;
	View o;
	look(b, O, o);
	if (o.five.size() > 1 || plies < 3)
		return false;

	vector<int> moves;
	if (o.five.size() == 1)
		moves = o.five;
	else
	{
		// a cell with two different completions is a double four
		for (size_t i = 0; i + 1 < x.four.size(); i++)
			if (x.four[i].first == x.four[i + 1].first)
				return true;
		if (plies < 5)
			return false;

		// Moves that make a four, then the cells of two windows with two stones
		for (const pair<int, int> &f : x.four)
			moves.push_back(f.first);
		sort_unique(moves);
		size_t fours = moves.size();
		const vector<int> &two = x.two;
		for (size_t i = 0; i + 1 < two.size(); i++)
		{
			bool isFirstOfSeveral = two[i] == two[i + 1] && (i == 0 || two[i - 1] != two[i]);
			if (isFirstOfSeveral && !binary_search(moves.begin(), moves.begin() + fours, two[i]))
				moves.push_back(two[i]);
		}
	}
	for (int p : moves)
	{
		int y = p / SIZE;
		int q = p % SIZE;
		if (q < MARGIN || y < MARGIN || q >= SIZE - MARGIN || y >= SIZE - MARGIN)
			continue;
		b.cells[y][q] = X;
		bool ok = o_loses(b, plies - 1, budget);
		b.cells[y][q] = 0;
		if (ok)
			return true;
	}
	return false;
}

// X to move; wins within `plies`? Remembers the results
static bool x_wins(Board &b, int plies, long &budget)
{
	u64 h = board_hash(b);
	auto it = memo.find(h);
	if (it != memo.end())
	{
		if (it->second.winPlies && it->second.winPlies <= plies)
			return true;
		if (it->second.failPlies >= plies)
			return false;
	}
	bool win = search_x_win(b, plies, budget);
	if (budget < 0)
		return win;
	MemoEntry &entry = memo[h];
	if (!win)
		entry.failPlies = (signed char)max<int>(entry.failPlies, plies);
	else if (entry.winPlies)
		entry.winPlies = (signed char)min<int>(entry.winPlies, plies);
	else
		entry.winPlies = (signed char)plies;
	return win;
}

// ---------------------------------------------------------------- structure of the proof

struct Proof
{
	unordered_map<string, Record> records;
	vector<Leaf> leaves;
	set<string> seen;	 // keys reached from the root
	vector<string> work; // keys to be visited
	size_t problems = 0;
	size_t oStates = 0;
	size_t xStates = 0;

	bool load(const char *file);
	void walk(const string &root);
	void visit(const string &key);
	void visit_x_state(const string &key, const Record &r, const Board &b, int shiftX, int shiftY);
	void visit_o_state(const string &key, const Record &r, const Board &b, int shiftX, int shiftY);
	void add_child(const Record &r, int x, int y, int c);
	void write_reached(const char *dump, const char *file) const;
};

// false: the file is broken
bool Proof::load(const char *file)
{
	ifstream f(file);
	string line;
	while (read_line(f, line))
	{
		vector<string> fields = split_fields(line);
		if (fields.size() != 4)
		{
			puts("bad line");
			return false;
		}
		records[fields[0]] = {parse_key(fields[0]), parse_tree(fields[1]), parse_solved(fields[2]), parse_solved(fields[3])};
	}
	return true;
}

void Proof::add_child(const Record &r, int x, int y, int c)
{
	vector<Stone> child = r.key;
	child.push_back({x, y, c});
	string key = normal_key(child);
	if (seen.insert(key).second)
		work.push_back(key);
}

// One winning move is enough
void Proof::visit_x_state(const string &key, const Record &r, const Board &b, int shiftX, int shiftY)
{
	xStates++;
	if (!r.win.empty())
	{
		const Move &m = r.win[0];
		Leaf leaf = {b, m.value - 1, key, true};
		leaf.board.cells[m.y + shiftY][m.x + shiftX] = X;
		leaves.push_back(leaf);
		return;
	}
	for (const Move &m : r.tree)
		if (m.value == TREE_WIN && b.cells[m.y + shiftY][m.x + shiftX] == 0)
		{
			add_child(r, m.x, m.y, X);
			return;
		}
	problems++;
	printf("X state without a win %s\n", key.c_str());
}

// Does the empty cell lie in a window that holds stones of one colour only?
static bool is_useful(const Board &b, int x, int y)
{
	for (int d = 0; d < 4; d++)
		for (int i = 0; i < 5; i++)
		{
			int count[3] = {0, 0, 0};
			bool isOnBoard = true;
			for (int k = 0; k < 5; k++)
			{
				int wx = x + (k - i) * DX[d];
				int wy = y + (k - i) * DY[d];
				if (wx < 0 || wy < 0 || wx >= SIZE || wy >= SIZE)
				{
					isOnBoard = false;
					break;
				}
				count[(int)b.cells[wy][wx]]++;
			}
			if (isOnBoard && (count[X] > 0) != (count[O] > 0))
				return true;
		}
	return false;
}

// Every useful reply must be covered
void Proof::visit_o_state(const string &key, const Record &r, const Board &b, int shiftX, int shiftY)
{
	oStates++;
	set<pair<int, int>> covered;
	for (const Move &m : r.tree)
		if (m.value == TREE_WIN)
		{
			covered.insert({m.x, m.y});
			add_child(r, m.x, m.y, O);
		}
	for (const Move &m : r.fail)
		if (covered.insert({m.x, m.y}).second)
		{
			Leaf leaf = {b, m.value - 1, key, false};
			leaf.board.cells[m.y + shiftY][m.x + shiftX] = O;
			leaves.push_back(leaf);
		}
	for (int y = 0; y < SIZE; y++)
		for (int x = 0; x < SIZE; x++)
			if (!b.cells[y][x] && is_useful(b, x, y) && !covered.count({x - shiftX, y - shiftY}))
			{
				problems++;
				printf("reply (%d,%d) is not covered in %s\n", x - shiftX, y - shiftY, key.c_str());
			}
}

void Proof::visit(const string &key)
{
	auto it = records.find(key);
	if (it == records.end())
	{
		printf("missing state %s\n", key.c_str());
		problems++;
		return;
	}
	const Record &r = it->second;

	// Put the position in the middle of the board
	int maxX = 0;
	int maxY = 0;
	for (const Stone &s : r.key)
	{
		maxX = max(maxX, s.x);
		maxY = max(maxY, s.y);
	}
	int shiftX = SIZE / 2 - maxX / 2;
	int shiftY = SIZE / 2 - maxY / 2;
	Board b = {};
	int stones = (int)r.key.size();
	int xStones = 0;
	for (const Stone &s : r.key)
	{
		b.cells[s.y + shiftY][s.x + shiftX] = (char)s.c;
		xStones += s.c == X;
	}

	if (xStones * 2 == stones)
		visit_x_state(key, r, b, shiftX, shiftY);
	else if (xStones * 2 == stones + 1)
		visit_o_state(key, r, b, shiftX, shiftY);
	else
	{
		problems++;
		printf("bad stone balance %s\n", key.c_str());
	}
}

void Proof::walk(const string &root)
{
	seen.insert(root);
	work.push_back(root);
	while (!work.empty())
	{
		string key = work.back();
		work.pop_back();
		visit(key);
	}
}

// The part of the dump the proof uses
void Proof::write_reached(const char *dump, const char *file) const
{
	ifstream in(dump);
	ofstream out(file, ios::binary);
	string line;
	while (read_line(in, line))
		if (seen.count(line.substr(0, line.find(';'))))
			out << line << '\n';
}

// ---------------------------------------------------------------- main

static int check_normal_form(const char *file)
{
	ifstream f(file);
	string line;
	size_t count = 0;
	size_t bad = 0;
	while (read_line(f, line))
	{
		vector<string> fields = split_fields(line);
		if (fields.size() != 4)
		{
			puts("bad line");
			return 1;
		}
		count++;
		if (normal_key(parse_key(fields[0])) != fields[0])
			bad++;
	}
	printf("keys %zu, not normal %zu\n", count, bad);
	return bad != 0;
}

// Searches with a growing length up to the one claimed by the dump
static bool confirm(Leaf &leaf, long &budget)
{
	memo.clear();
	bool ok = false;
	for (int plies = leaf.oToMove ? 2 : 1; plies <= leaf.plies && !ok && budget >= 0; plies += 2)
	{
		if (leaf.oToMove)
			ok = o_loses(leaf.board, plies, budget);
		else
			ok = x_wins(leaf.board, plies, budget);
	}
	return ok;
}

int main(int argc, char **argv)
{
	init_zobrist();
	if (string(argv[1]) == "-norm")
		return check_normal_form(argv[2]);

	// Structure: every state has a winning move or covers all the replies
	Proof proof;
	if (!proof.load(argv[1]))
		return 1;
	proof.walk(normal_key(parse_key(argc > 2 ? argv[2] : "000001")));
	if (getenv("REACHED"))
		proof.write_reached(argv[1], getenv("REACHED"));
	vector<Leaf> &leaves = proof.leaves;
	printf("states: O to move %zu, X to move %zu; solved leaves to check %zu; structural problems %zu\n", proof.oStates, proof.xStates, leaves.size(), proof.problems);
	if (getenv("COUNT_ONLY"))
		return proof.problems != 0;

	// Leaves
	size_t refuted = 0;
	size_t unknown = 0;
	const long leafBudget = getenv("BUDGET") ? atol(getenv("BUDGET")) : DEFAULT_BUDGET;
#pragma omp parallel for schedule(dynamic, 16) reduction(+ : refuted, unknown)
	for (int i = 0; i < (int)leaves.size(); i++)
	{
		long budget = leafBudget;
		if (confirm(leaves[i], budget))
			continue;
		if (budget < 0)
		{
			unknown++;
#pragma omp critical
			printf("leaf is out of budget: n=%d %s i=%d\n", leaves[i].plies, leaves[i].key.c_str(), i);
		}
		else
		{
			refuted++;
#pragma omp critical
			printf("leaf is not confirmed: n=%d %s\n", leaves[i].plies, leaves[i].key.c_str());
		}
	}
	bool isProven = refuted + unknown + proof.problems == 0;
	printf("leaves confirmed %zu, refuted %zu, out of budget %zu => %s\n", leaves.size() - refuted - unknown, refuted, unknown, isProven ? "PROOF IS CORRECT" : "NOT PROVEN");
	return !isProven;
}
