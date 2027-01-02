// Finds the X-winning part of a dump and samples states by win length: pick <dump> <samples per length>
#include "tool_common.h"
#include <map>
#include <set>

static constexpr int NO_WIN = 999;

struct DumpState
{
	std::string key;
	Record record;
	int plies = -1; // to the win of X, -1 = not computed yet
};

struct Dump
{
	std::vector<DumpState> states;
	std::unordered_map<u64, int> index; // normal form -> state
	int missing = 0;					// children that are not in the dump

	void load(const char *file);
	int find(const std::vector<Stone> &key) const; // -1 = not in the dump
	int win_plies(int i);
};

void Dump::load(const char *file)
{
	std::ifstream f(file);
	std::string line;
	while (std::getline(f, line))
	{
		DumpState s;
		s.record = parse_record(line);
		s.key = line.substr(0, line.find(';'));
		index[canon_key(s.record.key)] = (int)states.size();
		states.push_back(s);
	}
}

int Dump::find(const std::vector<Stone> &key) const
{
	auto it = index.find(canon_key(key));
	if (it == index.end())
		return -1;
	return it->second;
}

// Plies to the win of X: X takes the shortest way, O the longest
int Dump::win_plies(int i)
{
	DumpState &s = states[i];
	if (s.plies >= 0)
		return s.plies;
	const Record &r = s.record;
	bool xMove = x_to_move(r.key);
	int best = xMove ? NO_WIN : 0;
	auto update = [&](int plies)
	{ best = xMove ? std::min(best, plies) : std::max(best, plies); };
	for (const ScoredMove &m : xMove ? r.wins : r.fails)
		update(m.value);
	for (const ScoredMove &m : r.tree)
	{
		if (m.value != TREE_WIN)
			continue;
		int child = find(child_key(r.key, m));
		if (child < 0)
			missing++;
		else
			update(win_plies(child) + 1);
	}
	s.plies = best;
	return best;
}

int main(int argc, char **argv)
{
	Dump dump;
	dump.load(argv[1]);
	int samples = atoi(argv[2]);
	int root = dump.find(first_move_key());
	int rootPlies = dump.win_plies(root);
	printf("# root n=%d missing=%d\n", rootPlies, dump.missing);

	// Walk over the proof: the shortest winning move of X, all the replies of O
	std::map<int, std::vector<int>> byPlies[2]; // [X to move][plies]
	std::vector<int> work(1, root);
	std::set<int> seen = {root};
	while (!work.empty())
	{
		int i = work.back();
		work.pop_back();
		const Record &r = dump.states[i].record;
		bool xMove = x_to_move(r.key);
		byPlies[xMove][dump.states[i].plies].push_back(i);
		if (xMove && !r.wins.empty())
			continue;
		int best = -1;
		for (const ScoredMove &m : r.tree)
		{
			if (m.value != TREE_WIN)
				continue;
			int child = dump.find(child_key(r.key, m));
			if (child < 0)
				continue;
			if (!xMove)
			{
				if (seen.insert(child).second)
					work.push_back(child);
			}
			else if (best < 0 || dump.states[child].plies < dump.states[best].plies)
				best = child;
		}
		if (best >= 0 && seen.insert(best).second)
			work.push_back(best);
	}
	printf("# states in X-win tree: %zu\n", seen.size());

	// Evenly spaced samples of every length
	for (int xMove = 0; xMove < 2; xMove++)
		for (const auto &entry : byPlies[xMove])
		{
			const std::vector<int> &list = entry.second;
			printf("# %s n=%d count=%zu\n", xMove ? "X" : "O", entry.first, list.size());
			size_t count = std::min<size_t>(samples, list.size());
			for (size_t j = 0; j < count; j++)
				printf("%s %d %d\n", dump.states[list[j * list.size() / count]].key.c_str(), xMove, entry.first);
		}
}
