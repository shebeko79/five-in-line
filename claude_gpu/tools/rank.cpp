// Learns an ordering of X moves from the solver's own proofs.
//  rank <weights out> <holdout dump> <training dumps...>     prints how high the winning quiet move is ranked
#include "../src/pns.h"
#include <cmath>
using namespace std;

static constexpr int CANDIDATE_DISTANCE = 2;

// Gradient descent (Adam)
static constexpr int ITERATIONS = 300;
static constexpr double L2_PENALTY = 0.5;
static constexpr float LEARNING_RATE = 0.05f;
static constexpr float MEAN_DECAY = 0.9f;
static constexpr float SQUARE_DECAY = 0.99f;

// Position with a quiet winning move of X
struct Example
{
	vector<vector<int>> features; // of each candidate move, one for each direction
	vector<int> potentials;
	int win; // index of the winning move
};

static void load(const char *file, vector<Example> &examples)
{
	ifstream f(file);
	string line;
	while (getline(f, line))
	{
		Record r = parse_record(line);
		if (r.key.size() % 2 || r.tree.size() != 1)
			continue;

		// Position in the middle of the board; x and y of the dump start at zero
		int maxX = 0;
		int maxY = 0;
		for (const Stone &s : r.key)
		{
			maxX = max(maxX, s.x);
			maxY = max(maxY, s.y);
		}
		int shiftX = 16 - (maxX + 1) / 2;
		int shiftY = 16 - (maxY + 1) / 2;
		Board b = {};
		for (const Stone &s : r.key)
			put(b, s.c, cell(s.x + shiftX, s.y + shiftY));

		// Forced moves teach nothing
		vector<u16> fiveCells;
		Pns::fives(b, COLOR_O, fiveCells);
		if (!fiveCells.empty())
			continue;

		vector<u16> moves;
		Pns::legal(b, moves, CANDIDATE_DISTANCE);
		int winCell = cell(r.tree[0].x + shiftX, r.tree[0].y + shiftY);
		Example e;
		e.win = -1;
		for (u16 m : moves)
		{
			if (m == winCell)
				e.win = (int)e.features.size();
			vector<int> features;
			for (int d = 0; d < 4; d++)
				features.push_back(Pns::feature(b, m, d));
			e.features.push_back(features);
			e.potentials.push_back(Pns::potential(b, m));
		}
		if (e.win >= 0)
			examples.push_back(e);
	}
}

// Places of the winning moves in the order by the weights or, without them, by the static value
static void print_quality(const char *name, const vector<Example> &examples, const vector<float> *weights)
{
	static constexpr int TOP_COUNT = 4;
	static const int TOP[TOP_COUNT] = {1, 3, 5, 10};
	vector<int> ranks;
	double logLoss = 0;
	for (const Example &e : examples)
	{
		vector<double> values;
		for (size_t i = 0; i < e.features.size(); i++)
		{
			double v = 0;
			if (weights)
				for (int k : e.features[i])
					v += (*weights)[k];
			else
				v = e.potentials[i];
			values.push_back(v);
		}
		int rank = 0;
		double sum = 0;
		for (double v : values)
		{
			rank += v > values[e.win];
			sum += exp(v - values[e.win]);
		}
		ranks.push_back(rank);
		if (weights)
			logLoss += log(sum);
	}

	sort(ranks.begin(), ranks.end());
	size_t n = ranks.size();
	double top[TOP_COUNT] = {};
	for (int rank : ranks)
		for (int k = 0; k < TOP_COUNT; k++)
			top[k] += rank < TOP[k];
	printf("%-22s n=%zu top1 %.2f top3 %.2f top5 %.2f top10 %.2f median %d p90 %d nll %.3f\n", name, n, top[0] / n, top[1] / n, top[2] / n, top[3] / n, ranks[n / 2], ranks[n * 9 / 10], logLoss / n);
}

// Gradient of the log loss of a softmax over the moves of each example
static void add_gradient(const Example &e, const vector<float> &weights, vector<double> &gradient)
{
	vector<double> p(e.features.size());
	double best = -1e9;
	for (size_t i = 0; i < p.size(); i++)
	{
		p[i] = 0;
		for (int k : e.features[i])
			p[i] += weights[k];
		best = max(best, p[i]);
	}
	double sum = 0;
	for (double &v : p)
	{
		v = exp(v - best);
		sum += v;
	}
	for (size_t i = 0; i < p.size(); i++)
		for (int k : e.features[i])
			gradient[k] += p[i] / sum - ((int)i == e.win);
}

static vector<float> train(const vector<Example> &examples)
{
	vector<float> weights(WEIGHT_COUNT, 0);
	vector<float> mean(WEIGHT_COUNT, 0);
	vector<float> square(WEIGHT_COUNT, 0);
	vector<double> gradient(WEIGHT_COUNT);
	for (int step = 1; step <= ITERATIONS; step++)
	{
		for (int k = 0; k < WEIGHT_COUNT; k++)
			gradient[k] = L2_PENALTY * weights[k];
		for (const Example &e : examples)
			add_gradient(e, weights, gradient);
		for (int k = 0; k < WEIGHT_COUNT; k++)
		{
			mean[k] = MEAN_DECAY * mean[k] + 0.1f * (float)gradient[k];
			square[k] = SQUARE_DECAY * square[k] + 0.01f * (float)(gradient[k] * gradient[k]);
			weights[k] -= LEARNING_RATE * (mean[k] / (1 - pow(MEAN_DECAY, step))) / (sqrt(square[k] / (1 - pow(SQUARE_DECAY, step))) + 1e-6f);
		}
	}
	return weights;
}

int main(int argc, char **argv)
{
	vector<Example> holdout;
	vector<Example> training;
	load(argv[2], holdout);
	for (int i = 3; i < argc; i++)
		load(argv[i], training);

	vector<float> weights = train(training);
	printf("l2 %.1f\n", L2_PENALTY);
	print_quality("train", training, &weights);
	print_quality("holdout learned", holdout, &weights);
	FILE *f = fopen(argv[1], "wb");
	fwrite(weights.data(), sizeof(float), WEIGHT_COUNT, f);
	fclose(f);
	print_quality("holdout potential", holdout, nullptr);
}
