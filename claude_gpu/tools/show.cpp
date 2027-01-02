// show <dump> <key> [depth]: prints the state, its fails that needed the tree and X's winning moves, with a small picture
#include "tool_common.h"

typedef std::unordered_map<u64, std::string> DumpIndex; // normal form -> line

static bool contains(const std::vector<ScoredMove> &moves, int x, int y)
{
	for (const ScoredMove &m : moves)
		if (m.x == x && m.y == y)
			return true;
	return false;
}

// X and O - stones, * - solved winning move of X, + - move that leads to another state
static char cell_char(const Record &r, const std::vector<ScoredMove> &treeWins, int x, int y)
{
	if (x_to_move(r.key) && contains(r.wins, x, y))
		return '*';
	if (contains(treeWins, x, y))
		return '+';
	for (const Stone &s : r.key)
		if (s.x == x && s.y == y)
			return s.c == COLOR_X ? 'X' : 'O';
	return '.';
}

static void show(const DumpIndex &index, const std::vector<Stone> &key, int depth, int maxDepth)
{
	std::string pad(depth * 2, ' ');
	auto it = index.find(canon_key(key));
	if (it == index.end())
	{
		printf("%s(not in dump)\n", pad.c_str());
		return;
	}
	Record r = parse_record(it->second);
	bool xMove = x_to_move(r.key);
	std::vector<ScoredMove> treeWins;
	for (const ScoredMove &m : r.tree)
		if (m.value == TREE_WIN)
			treeWins.push_back(m);
	printf("%s%s stones=%zu treeX=%zu other=%zu solvedwin=%zu solvedfail=%zu\n", pad.c_str(), xMove ? "X to move" : "O to move", r.key.size(), treeWins.size(), r.tree.size() - treeWins.size(), r.wins.size(), r.fails.size());

	Box box = bounding_box(r.key);
	for (int y = box.minY - 1; y <= box.maxY + 1; y++)
	{
		printf("%s", pad.c_str());
		for (int x = box.minX - 1; x <= box.maxX + 1; x++)
			putchar(cell_char(r, treeWins, x, y));
		puts("");
	}
	if (xMove)
		for (const ScoredMove &m : r.wins)
			printf("%s win (%d,%d) n=%d\n", pad.c_str(), m.x, m.y, m.value);

	// Children: one is enough when X is to move
	if (depth >= maxDepth)
		return;
	for (const ScoredMove &m : treeWins)
	{
		printf("%s (%d,%d):\n", pad.c_str(), m.x, m.y);
		show(index, child_key(r.key, m), depth + 1, maxDepth);
		if (xMove)
			break;
	}
}

int main(int argc, char **argv)
{
	std::ifstream f(argv[1]);
	std::string line;
	DumpIndex index;
	while (std::getline(f, line))
		index[canon_key(parse_key(line.substr(0, line.find(';'))))] = line;
	int maxDepth = argc > 3 ? atoi(argv[3]) : 3;
	show(index, parse_key(argv[2]), 0, maxDepth);
}
