// VCT throughput on a large mixed batch: GPU vs CPU threads running the same code.
//  tput_vct <dump> <node limit> <max depth> <queries>
#include "../src/pns.h"
#include <omp.h>

static constexpr int LINE_STEP = 11; // every 11th line of the dump is used
static constexpr size_t TABLE_SIZE = 1 << 25;
static constexpr int CPU_SHARE = 20; // the CPU gets 1/20 of the queries

// All the replies to the O-to-move positions of the dump
static void load_queries(const char *file, size_t count, std::vector<Board> &positions, std::vector<VcfQuery> &queries)
{
	std::ifstream f(file);
	std::string line;
	int lineNumber = 0;
	while (std::getline(f, line) && queries.size() < count)
	{
		if (lineNumber++ % LINE_STEP)
			continue;
		std::vector<Stone> key = parse_key(line.substr(0, line.find(';')));
		if (key.size() % 2 == 0)
			continue;
		Board b = key_board(key);
		u32 index = (u32)positions.size();
		positions.push_back(b);
		std::vector<u16> moves;
		Pns::legal(b, moves, ANY_DISTANCE);
		for (u16 r : moves)
			queries.push_back({index, r, NO_CELL, COLOR_O, 0, COLOR_X, 0, NO_HINT});
	}
}

static void measure_gpu(int slots, const std::vector<Board> &positions, const std::vector<VcfQuery> &queries, u32 limit, int maxDepth)
{
	Gpu gpu(slots);
	gpu.set_positions(positions);

	// The first call starts the server thread and is not measured
	std::vector<VcfResult> results;
	std::vector<VcfQuery> one(1, queries[0]);
	gpu.vct(one, results, 1, 0);
	gpu.clear_table();
	gpu.seconds = 0;
	gpu.nodes = 0;
	gpu.vct(queries, results, limit, maxDepth);

	size_t wins = 0;
	size_t limits = 0;
	for (const VcfResult &r : results)
	{
		wins += r.ok == OUT_WIN;
		limits += r.ok == OUT_LIMIT;
	}
	printf("GPU threads=%d queries=%zu win=%zu lim=%zu %.2fs %.1fMn %.1fMn/s\n", slots, queries.size(), wins, limits, gpu.seconds, gpu.nodes / 1e6, gpu.nodes / 1e6 / gpu.seconds);
}

static void measure_cpu(const std::vector<Board> &positions, const std::vector<VcfQuery> &queries, size_t count, u32 limit, int maxDepth)
{
	std::vector<u64> table(TABLE_SIZE);
	u64 nodes = 0;
	size_t wins = 0;
	double start = now();
#pragma omp parallel reduction(+ : nodes, wins)
	{
		static thread_local Vct search;
#pragma omp for schedule(dynamic, 64)
		for (int i = 0; i < (int)count; i++)
		{
			search.board = positions[queries[i].pos];
			put(search.board, COLOR_O, queries[i].s1);
			search.init(COLOR_X, maxDepth);
			wins += run_search(search, table.data(), table.size() - 1, limit) == OUT_WIN;
			nodes += search.nodes;
		}
	}
	double seconds = now() - start;
	printf("CPU %d threads: queries=%zu win=%zu %.2fs %.1fMn/s\n", omp_get_max_threads(), count, wins, seconds, nodes / 1e6 / seconds);
}

int main(int argc, char **argv)
{
	u32 limit = atoi(argv[2]);
	int maxDepth = atoi(argv[3]);
	size_t count = atoi(argv[4]);
	std::vector<Board> positions;
	std::vector<VcfQuery> queries;
	load_queries(argv[1], count, positions, queries);
	for (int slots : {12288, 24576, 49152})
		measure_gpu(slots, positions, queries, limit, maxDepth);
	measure_cpu(positions, queries, std::min(queries.size(), count / CPU_SHARE), limit, maxDepth);
}
