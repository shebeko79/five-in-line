// solver [options] <key>...   proves that X wins in the given positions
#include "emit.h"
#include <cstring>

static constexpr int DEFAULT_GPU_SLOTS = 12288;
static constexpr double LEARNED_PRIOR_SCALE = 2; // when -pw is given without -pk

struct Options
{
	Params params;
	u32 tableLog = 0;	// of the GPU, 0 = by the free memory
	u32 sliceSteps = 0; // 0 = default
	std::vector<std::string> keys;
	std::vector<std::string> knownFiles;
	std::string dumpFile;
	std::string partialFile;
	int partialStones = 8;
	int traceDepth = 0;
};

// The card is opened before the other options are read
static int parse_gpu_slots(int argc, char **argv)
{
	int slots = DEFAULT_GPU_SLOTS;
	for (int i = 1; i + 1 < argc; i++)
		if (!strcmp(argv[i], "-gt"))
			slots = atoi(argv[i + 1]);
	return slots;
}

static bool load_weights(const char *file, std::vector<float> &weights)
{
	std::ifstream f(file, std::ios::binary);
	weights.resize(WEIGHT_COUNT);
	f.read((char *)weights.data(), WEIGHT_COUNT * sizeof(float));
	return (bool)f;
}

// First field of every line
static void load_keys(const char *file, std::vector<std::string> &keys)
{
	std::ifstream f(file);
	std::string line;
	while (f >> line)
		keys.push_back(line.substr(0, line.find(';')));
}

static bool parse_options(int argc, char **argv, Options &o)
{
	Params &p = o.params;
	for (int i = 1; i < argc; i++)
	{
		std::string a = argv[i];
		auto value = [&]
		{ return atof(argv[++i]); };

		// Input and output
		if (a == "-f")
			load_keys(argv[++i], o.keys);
		else if (a == "-o")
			o.dumpFile = argv[++i];
		else if (a == "-db")
			o.knownFiles.push_back(argv[++i]);
		else if (a == "-po")
			o.partialFile = argv[++i];
		else if (a == "-pn")
			o.partialStones = (int)value();
		else if (a == "-tr")
			o.traceDepth = (int)value();
		else if (a == "-s")
			p.verbose = false;

		// Batches, threads, time
		else if (a == "-t")
			p.timeLimit = value();
		else if (a == "-cpu")
			p.cpuOnly = true;
		else if (a == "-gt")
			i++; // see parse_gpu_slots
		else if (a == "-tt")
			o.tableLog = (u32)value();
		else if (a == "-sl")
			o.sliceSteps = (u32)value();
		else if (a == "-b")
			p.batch = (u32)value();
		else if (a == "-la")
			p.lanes = (u32)value();
		else if (a == "-ms")
			p.maxMisses = (u32)value();

		// Limits of the threat searches
		else if (a == "-lp")
			p.winLimit = (u32)value();
		else if (a == "-ln")
			p.passLimit = (u32)value();
		else if (a == "-lo")
			p.oWinLimit = (u32)value();
		else if (a == "-lr")
			p.replyLimit = (u32)value();
		else if (a == "-lw")
			p.warmLimit = (u32)value();
		else if (a == "-lrw")
			p.warmReplyLimit = (u32)value();
		else if (a == "-m")
			p.maxDepth = (int)value();
		else if (a == "-l2")
			p.stageLimit[0] = (u32)value();
		else if (a == "-l3")
			p.stageLimit[1] = (u32)value();
		else if (a == "-t2")
			p.stageReplies[0] = (u32)value();
		else if (a == "-t3")
			p.stageReplies[1] = (u32)value();

		// Deep searches on spare CPU threads
		else if (a == "-wk")
			p.deepWorkers = (u32)value();
		else if (a == "-dv")
			p.deepVisits = (u32)value();
		else if (a == "-dl")
			p.deepLimit = (u64)value();
		else if (a == "-lifo")
			p.deepLifo = true;

		// Terms of the proof numbers
		else if (a == "-4")
			p.fourCost = (u32)value();
		else if (a == "-th")
			p.threatCost = (u32)value();
		else if (a == "-n")
			p.nullCost = (u32)value();
		else if (a == "-q")
			p.quietCost = (u32)value();
		else if (a == "-r")
			p.restCost = (u32)value();
		else if (a == "-w")
			p.aliveCost = (u32)value();
		else if (a == "-v")
			p.virtualLoss = (u32)value();

		// Move generation and order
		else if (a == "-d")
			p.moveDistance = (int)value();
		else if (a == "-nosib")
			p.siblingHints = false;
		else if (a == "-k")
			p.rankStep = (u32)value();
		else if (a == "-pw")
		{
			if (!load_weights(argv[++i], p.weights))
			{
				puts("bad weights file");
				return false;
			}
			p.priorScale = LEARNED_PRIOR_SCALE;
		}
		else if (a == "-pk")
			p.priorScale = value();

		else
			o.keys.push_back(a);
	}
	return true;
}

static void solve_key(Gpu &gpu, const Options &o, const std::string &key)
{
	Pns pns(gpu);
	pns.params = o.params;
	for (const std::string &file : o.knownFiles)
		pns.load_known(file);
	gpu.seconds = 0;
	gpu.nodes = 0;
	gpu.queries = 0;

	u32 root = pns.make_root(parse_key(key));
	pns.solve(root);
	printf("%s ", key.c_str());
	pns.report(root);
	if (o.traceDepth)
		pns.trace(root, 0, o.traceDepth);

	if (pns.nodes[root].state == S_WIN)
	{
		if (!o.dumpFile.empty())
		{
			Emit emit(pns);
			emit.run(root, o.dumpFile.c_str());
		}
	}
	else if (!o.partialFile.empty())
	{
		Emit emit(pns);
		emit.partial(o.partialStones, o.partialFile.c_str());
	}
	printf("known positions met: %llu\n", (unsigned long long)pns.knownHits);
}

int main(int argc, char **argv)
{
	Gpu gpu(parse_gpu_slots(argc, argv));
	Options options;
	if (!parse_options(argc, argv, options))
		return 1;
	gpu.tableLog = options.tableLog;
	if (options.sliceSteps)
		gpu.sliceSteps = options.sliceSteps;
	for (const std::string &key : options.keys)
		solve_key(gpu, options, key);
}
