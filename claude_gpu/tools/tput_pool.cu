// Raw speed of the search pool with more jobs than it can hold: tput_pool <dump> <limit> <jobs> then pairs <slots> <slice>
#include "../src/pns.h"

static constexpr size_t MAX_POSITIONS = 1000;
static constexpr int LINE_STEP = 7; // every 7th line of the dump is used
static constexpr int MAX_DEPTH = 24;

// Positions of the dump with O to move and searches with two O stones more, X to move: mostly long ones without a win
static void load_queries(const char *file, std::vector<Board> &positions, std::vector<VcfQuery> &queries)
{
	std::ifstream f(file);
	std::string line;
	int lineNumber = 0;
	while (std::getline(f, line) && positions.size() < MAX_POSITIONS)
	{
		if (lineNumber++ % LINE_STEP)
			continue;
		std::vector<Stone> key = parse_key(line.substr(0, line.find(';')));
		if (key.size() % 2 == 0 || key.size() < 5)
			continue;
		Board b = key_board(key);
		u32 index = (u32)positions.size();
		positions.push_back(b);
		std::vector<u16> moves;
		Pns::legal(b, moves, ANY_DISTANCE);
		for (u16 r : moves)
			for (u16 m : moves)
				if (m != r && (m + r) % 5 == 0)
					queries.push_back({index, r, m, COLOR_O, COLOR_O, COLOR_X, 0, NO_HINT});
	}
}

static void measure(int slots, int slice, const std::vector<Board> &positions, const std::vector<VcfQuery> &queries, u32 limit)
{
	Gpu gpu(slots);
	gpu.sliceSteps = slice;
	gpu.set_positions(positions);
	std::vector<VcfResult> results;

	// The first call starts the server thread and is not measured
	std::vector<VcfQuery> one(1, queries[0]);
	gpu.vct(one, results, 1, 0);
	gpu.seconds = 0;
	gpu.nodes = 0;
	gpu.slices = 0;
	gpu.busySum = 0;

	double start = now();
	gpu.vct(queries, results, limit, MAX_DEPTH);
	double seconds = now() - start;

	size_t wins = 0;
	size_t limits = 0;
	for (const VcfResult &r : results)
	{
		wins += r.ok == OUT_WIN;
		limits += r.ok == OUT_LIMIT;
	}
	printf("slots=%d slice=%d jobs=%zu win=%zu lim=%zu %.2fs %.1fMn/s %.2fms/slice live %.0f\n", gpu.threads, slice, queries.size(), wins, limits, seconds, gpu.nodes / 1e6 / seconds, 1000 * seconds / gpu.slices, (double)gpu.busySum / gpu.slices);
	fflush(stdout);
}

int main(int argc, char **argv)
{
	u32 limit = atoi(argv[2]);
	size_t jobCount = atoi(argv[3]);
	std::vector<Board> positions;
	std::vector<VcfQuery> all;
	load_queries(argv[1], positions, all);
	std::vector<VcfQuery> queries;
	for (size_t i = 0; i < jobCount; i++)
		queries.push_back(all[mix64(i) % all.size()]);
	for (int i = 4; i + 1 < argc; i += 2)
		measure(atoi(argv[i]), atoi(argv[i + 1]), positions, queries, limit);
}
