// VCT on all replies of O-to-move keys, CPU only, with growing depth/budget
//  cpu_vct <keys file> then pairs <max depth> <node limit>
#include "../src/pns.h"
#include <memory>

static constexpr size_t TABLE_SIZE = (size_t)1 << 24;
static constexpr double TIME_LIMIT = 20; // seconds for a key

// Each pair of arguments is a round over the replies that the previous rounds have not refuted
static std::string examine(const std::string &text, int argc, char **argv)
{
	std::vector<u64> table(TABLE_SIZE);
	Board b = key_board(parse_key(text));
	std::vector<u16> moves;
	Pns::legal(b, moves, ANY_DISTANCE);
	size_t total = moves.size();
	std::unique_ptr<Vct> search(new Vct);
	std::string report;
	double start = now();
	for (int i = 2; i + 1 < argc; i += 2)
	{
		int maxDepth = atoi(argv[i]);
		u32 limit = atoi(argv[i + 1]);
		std::vector<u16> rest;
		u64 nodes = 0;
		int limits = 0;
		for (u16 r : moves)
		{
			search->board = b;
			put(search->board, COLOR_O, r);
			search->init(COLOR_X, maxDepth);
			Outcome ok = run_search(*search, table.data(), table.size() - 1, limit);
			limits += ok == OUT_LIMIT;
			nodes += search->nodes;
			if (ok != OUT_WIN)
				rest.push_back(r);
		}
		moves = rest;
		char round[200];
		snprintf(round, sizeof(round), "| d%d: left %zu/%zu lim %d %.2fMn %.2fs ", maxDepth, moves.size(), total, limits, nodes / 1e6, now() - start);
		report += round;
		if (moves.empty() || now() - start > TIME_LIMIT)
			break;
	}
	return report;
}

int main(int argc, char **argv)
{
	std::ifstream f(argv[1]);
	std::vector<std::string> keys;
	std::string text;
	while (f >> text)
		keys.push_back(text);
#pragma omp parallel for schedule(dynamic, 1)
	for (int i = 0; i < (int)keys.size(); i++)
	{
		std::string report = examine(keys[i], argc, argv);
#pragma omp critical
		{
			printf("%d: %s\n", i + 1, report.c_str());
			fflush(stdout);
		}
	}
}
