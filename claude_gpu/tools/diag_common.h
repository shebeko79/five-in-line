// Common part of diag.cpp and diag2.cpp
#pragma once
#include "tool_common.h"
#include <map>
#include <set>

static constexpr size_t DIAG_TABLE_SIZE = (size_t)1 << 26;
static constexpr int CANDIDATE_DISTANCE = 2;
static constexpr int UNKNOWN_COUNT = 9999;

// Searches for a win after a pass
static constexpr int PASS_DEPTH = 24;
static constexpr u32 PASS_LIMIT = 4000;
static constexpr u32 DUMP_MOVE_LIMIT = 3000000; // for the move of the dump

// Searches against the replies
static constexpr int REPLY_DEPTH = 16;
static constexpr u32 REPLY_LIMIT = 500;

// Growing limits of diag2
static constexpr int BUDGET_COUNT = 4;
static constexpr u32 BUDGETS[BUDGET_COUNT] = {500, 5000, 50000, 500000};
static constexpr int BUDGET_DEPTH = 28;

// State with X to move and its winning move in the dump
struct WinningMove
{
	int record;
	int x;
	int y;
};

// What is known about a candidate move of X
struct MoveInfo
{
	u16 move;
	int potential;
	u32 passNodes = 0; // nodes of the win after a pass, 0 = no win
	int passPlies = 0;
	int survivors = UNKNOWN_COUNT; // replies that are not refuted
};

struct Diagnostics
{
	std::vector<Record> records;
	std::unordered_map<u64, int> index; // normal form -> record
	std::vector<u64> table = std::vector<u64>(DIAG_TABLE_SIZE);

	void load(const char *file);
	std::map<int, std::vector<WinningMove>> walk() const;
	Outcome search_win(Vct &search, const Board &b, u32 limit, int maxDepth, int nullReply);
	void examine_moves(const Board &b, std::vector<MoveInfo> &moves, int dumpMove);
	void print_budgets(const Board &b, const MoveInfo *dumpMove);
	void examine(const WinningMove &w, bool withBudgets);
};

inline void Diagnostics::load(const char *file)
{
	std::ifstream f(file);
	std::string line;
	while (std::getline(f, line))
	{
		Record r = parse_record(line);
		index[canon_key(r.key)] = (int)records.size();
		records.push_back(std::move(r));
	}
}

// Walks over the X-win proof from the first move; returns the states that X wins through the tree, by the number of stones
inline std::map<int, std::vector<WinningMove>> Diagnostics::walk() const
{
	std::map<int, std::vector<WinningMove>> found;
	std::vector<int> work(1, index.at(canon_key(first_move_key())));
	std::set<int> seen(work.begin(), work.end());
	while (!work.empty())
	{
		int i = work.back();
		work.pop_back();
		const Record &r = records[i];
		bool xMove = x_to_move(r.key);
		if (xMove && !r.wins.empty())
			continue;
		for (const ScoredMove &m : r.tree)
		{
			if (m.value != TREE_WIN)
				continue;
			auto it = index.find(canon_key(child_key(r.key, m)));
			if (it == index.end())
				continue;
			if (xMove)
				found[(int)r.key.size()].push_back({i, m.x, m.y});
			if (seen.insert(it->second).second)
				work.push_back(it->second);
			if (xMove)
				break;
		}
	}
	return found;
}

inline Outcome Diagnostics::search_win(Vct &search, const Board &b, u32 limit, int maxDepth, int nullReply)
{
	search.board = b;
	search.init(COLOR_X, maxDepth, nullReply);
	return run_search(search, table.data(), table.size() - 1, limit);
}

// Searches after every candidate move: the win after a pass, then the replies to the moves that have one
inline void Diagnostics::examine_moves(const Board &b, std::vector<MoveInfo> &moves, int dumpMove)
{
#pragma omp parallel
	{
		static thread_local Vct search;
#pragma omp for schedule(dynamic, 1)
		for (int i = 0; i < (int)moves.size(); i++)
		{
			MoveInfo &info = moves[i];
			Board after = b;
			put(after, COLOR_X, info.move);
			u32 limit = info.move == dumpMove ? DUMP_MOVE_LIMIT : PASS_LIMIT;
			if (search_win(search, after, limit, PASS_DEPTH, NO_CELL) == OUT_WIN)
			{
				info.passNodes = search.nodes;
				info.passPlies = search.plies[0];
			}
		}
#pragma omp for schedule(dynamic, 1)
		for (int i = 0; i < (int)moves.size(); i++)
		{
			MoveInfo &info = moves[i];
			if (!info.passNodes)
				continue;
			Board after = b;
			put(after, COLOR_X, info.move);
			std::vector<u16> replies;
			Pns::legal(after, replies, ANY_DISTANCE);
			int survivors = 0;
			for (u16 r : replies)
			{
				Board position = after;
				put(position, COLOR_O, r);
				if (search_win(search, position, REPLY_LIMIT, REPLY_DEPTH, r) != OUT_WIN)
					survivors++;
			}
			info.survivors = survivors;
		}
	}
}

// How many replies to the move of the dump are left at each limit
inline void Diagnostics::print_budgets(const Board &b, const MoveInfo *dumpMove)
{
	int left[BUDGET_COUNT] = {};
	double seconds[BUDGET_COUNT] = {};
	if (dumpMove && dumpMove->passNodes > 1 && dumpMove->passPlies > 3)
	{
		Board after = b;
		put(after, COLOR_X, dumpMove->move);
		std::vector<u16> replies;
		Pns::legal(after, replies, ANY_DISTANCE);
		for (int k = 0; k < BUDGET_COUNT; k++)
		{
			double start = now();
			std::vector<u8> isOpen(replies.size(), 0);
#pragma omp parallel for schedule(dynamic, 1)
			for (int i = 0; i < (int)replies.size(); i++)
			{
				static thread_local Vct search;
				Board position = after;
				put(position, COLOR_O, replies[i]);
				isOpen[i] = search_win(search, position, BUDGETS[k], BUDGET_DEPTH, replies[i]) != OUT_WIN;
			}
			std::vector<u16> rest;
			for (size_t i = 0; i < replies.size(); i++)
				if (isOpen[i])
					rest.push_back(replies[i]);
			replies = rest;
			left[k] = (int)replies.size();
			seconds[k] = now() - start;
		}
	}
	printf("   replies left 500:%d 5k:%d (%.1fs) 50k:%d (%.1fs) 500k:%d (%.1fs)\n", left[0], left[1], seconds[1], left[2], seconds[2], left[3], seconds[3]);
}

// Compares the move of the dump with the other candidates and prints a line of the report
inline void Diagnostics::examine(const WinningMove &w, bool withBudgets)
{
	const Record &r = records[w.record];
	double start = now();
	Box box = bounding_box(r.key);
	Board b = key_board(r.key);
	int dumpMove = cell(w.x + box.shift_x(), w.y + box.shift_y());

	std::vector<u16> cells;
	Pns::legal(b, cells, CANDIDATE_DISTANCE);
	std::vector<MoveInfo> moves;
	for (u16 p : cells)
	{
		MoveInfo info;
		info.move = p;
		info.potential = Pns::potential(b, p);
		moves.push_back(info);
	}
	examine_moves(b, moves, dumpMove);

	const MoveInfo *dumpInfo = nullptr;
	for (const MoveInfo &info : moves)
		if (info.move == dumpMove)
			dumpInfo = &info;
	if (withBudgets)
		print_budgets(b, dumpInfo);
	if (!dumpInfo)
	{
		printf("%2zu %3zu | move farther than 2 cells\n", r.key.size(), moves.size());
		fflush(stdout);
		return;
	}

	int potentialRank = 1;
	int survivorRank = 1;
	int passing = 0;
	int bestSurvivors = UNKNOWN_COUNT;
	for (const MoveInfo &info : moves)
	{
		if (info.potential > dumpInfo->potential)
			potentialRank++;
		if (info.survivors < dumpInfo->survivors)
			survivorRank++;
		passing += info.passNodes && info.passNodes <= PASS_LIMIT;
		bestSurvivors = std::min(bestSurvivors, info.survivors);
	}
	printf("%2zu %3zu | %3d %8u(%2d) | %4d | %3d | %3d | %3d | %.1f\n", r.key.size(), moves.size(), potentialRank, dumpInfo->passNodes, dumpInfo->passPlies, dumpInfo->survivors, passing, survivorRank, bestSurvivors, now() - start);
	fflush(stdout);
}

inline int run_diagnostics(int argc, char **argv, bool withBudgets)
{
	if (argc < 5)
	{
		puts("usage: <dump> <minStones> <maxStones> <maxStates>");
		return 1;
	}
	int minStones = atoi(argv[2]);
	int maxStones = atoi(argv[3]);
	size_t maxStates = atoi(argv[4]);
	static Diagnostics diagnostics;
	diagnostics.load(argv[1]);

	// Evenly spaced samples for every number of stones
	std::vector<WinningMove> samples;
	for (const auto &entry : diagnostics.walk())
	{
		const std::vector<WinningMove> &list = entry.second;
		printf("# stones %d: %zu inner X states\n", entry.first, list.size());
		if (entry.first < minStones || entry.first > maxStones)
			continue;
		size_t count = std::min(maxStates, list.size());
		for (size_t j = 0; j < count; j++)
			samples.push_back(list[j * list.size() / count]);
	}
	puts("# st cand | dump move: potRank passNodes(d) | survivors | cands passing 4k | rank by survivors | best survivors | sec");
	fflush(stdout);
	for (const WinningMove &w : samples)
		diagnostics.examine(w, withBudgets);
	return 0;
}
