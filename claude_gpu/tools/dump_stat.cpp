// Prints structure statistics of a solved-tree dump: dump_stat <dump> [any word = list the states with three stones too]
#include "../src/dump.h"
#include <cstdio>
#include <algorithm>
#include <map>

static constexpr int BRANCHING_STEP = 20; // of the histogram

static void print_histogram(const char *title, const std::map<int, int> &histogram)
{
	printf("%s:", title);
	for (const auto &entry : histogram)
		printf(" %d:%d", entry.first, entry.second);
	puts("");
}

int main(int argc, char **argv)
{
	int listedStones = argc > 2 ? 3 : 2; // states with so many stones are printed
	std::ifstream f(argv[1]);
	std::map<int, int> stones;
	std::map<int, int> boxes;
	std::map<std::string, int> kinds;
	std::map<int, int> winPlies;
	std::map<int, int> failPlies;
	std::map<int, int> branching;
	std::string line;
	while (std::getline(f, line))
	{
		Record r = parse_record(line);
		int count = (int)r.key.size();
		bool oToMove = count % 2;
		Box box = bounding_box(r.key);
		stones[count]++;
		boxes[std::max(box.maxX - box.minX, box.maxY - box.minY) + 1]++;

		// What the line consists of
		int treeWins = 0;
		int treeFails = 0;
		int neutral = 0;
		for (const ScoredMove &m : r.tree)
		{
			if (m.value == TREE_WIN)
				treeWins++;
			else if (m.value == -TREE_WIN)
				treeFails++;
			else
				neutral++;
		}
		std::string kind = oToMove ? "O-move" : "X-move";
		if (treeWins)
			kind += " treewin";
		if (treeFails)
			kind += " treefail";
		if (neutral)
			kind += " neutral";
		if (r.wins.size())
			kind += " solvedwin";
		if (r.fails.size())
			kind += " solvedfail";
		kinds[kind]++;

		// Lengths of the solved wins
		if (oToMove)
		{
			for (const ScoredMove &m : r.fails)
				failPlies[m.value]++;
			branching[(int)(r.tree.size() + r.fails.size()) / BRANCHING_STEP * BRANCHING_STEP]++;
		}
		else
			for (const ScoredMove &m : r.wins)
				winPlies[m.value]++;

		if (count <= listedStones)
			printf("L=%d %s tw=%d tf=%d o=%d w=%d f=%d\n", count, line.substr(0, line.find(';')).c_str(), treeWins, treeFails, neutral, (int)r.wins.size(), (int)r.fails.size());
	}
	print_histogram("stones", stones);
	print_histogram("bbox", boxes);
	for (const auto &entry : kinds)
		printf("%8d %s\n", entry.second, entry.first.c_str());
	print_histogram("X solved_win n", winPlies);
	print_histogram("O solved_fail n", failPlies);
	print_histogram("O branching", branching);
}
