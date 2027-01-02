// VCT on all replies of O-to-move keys: GPU vs one CPU core running the same code.
//  bench_vct <keys file> <node limit> <max depth>
#include "../src/pns.h"

static constexpr size_t TABLE_SIZE = 1 << 22;

static void compare(Gpu &gpu, const std::vector<Stone> &key, u32 limit, int maxDepth, std::vector<u64> &table)
{
	// One search for each reply
	Board b = key_board(key);
	std::vector<u16> moves;
	Pns::legal(b, moves, ANY_DISTANCE);
	std::vector<VcfQuery> queries;
	for (u16 r : moves)
		queries.push_back({0, r, NO_CELL, COLOR_O, 0, COLOR_X, 0, NO_HINT});

	// GPU; the first call starts the server thread and is not measured
	std::vector<VcfResult> results;
	gpu.set_positions({b});
	gpu.vct({queries[0]}, results, 1, 0);
	gpu.clear_table();
	gpu.seconds = 0;
	gpu.nodes = 0;
	gpu.vct(queries, results, limit, maxDepth);
	double gpuSeconds = gpu.seconds;

	// CPU
	std::fill(table.begin(), table.end(), 0);
	static Vct search;
	u64 cpuNodes = 0;
	int cpuWins = 0;
	double start = now();
	for (const VcfQuery &q : queries)
	{
		search.board = b;
		put(search.board, COLOR_O, q.s1);
		search.init(COLOR_X, maxDepth);
		cpuWins += run_search(search, table.data(), table.size() - 1, limit) == OUT_WIN;
		cpuNodes += search.nodes;
	}
	double cpuSeconds = now() - start;

	int gpuWins = 0;
	int gpuLimits = 0;
	int maxPlies = 0;
	for (const VcfResult &r : results)
	{
		gpuWins += r.ok == OUT_WIN;
		gpuLimits += r.ok == OUT_LIMIT;
		if (r.ok == OUT_WIN)
			maxPlies = std::max<int>(maxPlies, r.plies);
	}
	printf("stones=%zu replies=%zu", key.size(), queries.size());
	printf(" | GPU win=%d lim=%d maxn=%d %.3fs %.1fMn (%.1fMn/s)", gpuWins, gpuLimits, maxPlies, gpuSeconds, gpu.nodes / 1e6, gpu.nodes / 1e6 / gpuSeconds);
	printf(" | CPU win=%d %.3fs %.2fMn (%.2fMn/s)\n", cpuWins, cpuSeconds, cpuNodes / 1e6, cpuNodes / 1e6 / cpuSeconds);
}

int main(int argc, char **argv)
{
	std::ifstream f(argv[1]);
	u32 limit = atoi(argv[2]);
	int maxDepth = atoi(argv[3]);
	Gpu gpu;
	std::vector<u64> table(TABLE_SIZE);
	std::string text;
	while (f >> text)
	{
		std::vector<Stone> key = parse_key(text);
		if (key.size() % 2)
			compare(gpu, key, limit, maxDepth, table);
	}
}
