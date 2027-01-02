// Proof-number search on the CPU; leaves are expanded in batches by threat searches on the GPU.
//  pns.cpp        - the tree: making nodes, proof numbers, selection of leaves, the main loop
//  pns_moves.cpp  - static functions on positions: move generation, move values, normal form
//  pns_expand.cpp - expansion of a batch of leaves
//  pns_report.cpp - progress and diagnostics
#pragma once
#include "gpu.h"
#include "vct.h"
#include "dump.h"
#include <unordered_map>
#include <unordered_set>
#include <thread>
#include <mutex>
#include <atomic>
#include <deque>
#include <algorithm>
#include <cstdio>
#include <cstdlib>

constexpr u32 INF = 100000000;
constexpr u32 NO_NODE = 0xffffffffu;
constexpr int NO_KID = -1;
constexpr int ANY_DISTANCE = 9;		   // for Pns::legal: no limit on the distance to the stones
constexpr int WEIGHT_COUNT = 2 * 6561; // weights of the learned move order: two line kinds, 3^8 patterns
constexpr int STAGE_COUNT = 2;

using Stones = std::vector<u16>[2]; // cells of X and of O, in the order of play

struct Params
{
	// Batches and threads
	u32 batch = 128;	 // leaves in a batch
	u32 lanes = 8;		 // batches in work at the same time
	u32 maxMisses = 200; // give up filling a batch after so many failed descents
	bool cpuOnly = false;
	double timeLimit = 60; // seconds
	bool verbose = true;

	// Node limits and depths of the threat searches
	u32 winLimit = 3000; // does X win by threats in a new node?
	int winDepth = 20;
	u32 passLimit = 200; // does X win after its move if O passes?
	u32 oWinLimit = 200; // does O win by threats after the move of X?
	int oWinDepth = 10;
	u32 replyLimit = 200;	   // is the reply of O refuted?
	u32 warmLimit = 15000;	   // refutation of the pass, before the replies to a quiet move
	u32 warmReplyLimit = 3000; // the replies themselves in a batch with such moves
	int maxDepth = 24;

	// Longer searches of the last open replies to a quiet move
	u32 stageLimit[STAGE_COUNT] = {0, 0};	  // node limit, 0 = stage is off
	u32 stageReplies[STAGE_COUNT] = {30, 12}; // only when at most so many replies are open

	// Long searches of often visited nodes on spare CPU threads
	u32 deepWorkers = 5;
	u32 deepVisits = 2; // visits before the first one
	u64 deepLimit = 60000;
	bool deepLifo = false;

	// Terms added to the proof numbers to order the moves
	u32 fourCost = 5; // four
	u32 threatCost = 0;
	u32 nullCost = 3;	// threat that has not been examined yet
	u32 quietCost = 12; // quiet move
	u32 restCost = 6;	// all the moves but the hinted one
	u32 aliveCost = 0;	// disproof number, for each further move
	u32 virtualLoss = 3;

	// Move generation and order
	int moveDistance = 2; // candidate moves of X: distance to the stones
	bool siblingHints = true;
	u32 rankStep = 5;			// tenths, static order of the quiet moves
	double priorScale = 0;		// scale of the learned order
	std::vector<float> weights; // learned order, empty = static
};

// Reply of O that the threat searches have not refuted
struct Reply
{
	u16 move;
	Outcome result;
	u32 child; // node id, valid when And::made is set
};

enum Kind : u8
{
	K_THREAT, // X threatens to win, replies are known
	K_PASS,	  // quiet move: first X has to win after a pass of O
	K_FULL,	  // quiet move with all the replies
	K_REST,	  // placeholder for the moves that have not been generated yet
	K_NULL,	  // threat whose replies have not been examined yet
	KIND_COUNT,
};

// Move of X with the replies of O
struct And
{
	u16 move = NO_CELL;
	u16 prior = 0; // added to the proof number of a quiet move
	Kind kind = K_THREAT;
	u8 plies = 0;
	bool made = false;	   // nodes of the replies exist
	u16 passWin = NO_CELL; // winning move after the pass, a hint for the replies
	u32 pn = 1;
	u32 dn = 1;
	std::vector<Reply> replies;
};

enum State : u8
{
	S_NEW,
	S_OPEN,
	S_WIN,
	S_LOST
};

// Link to the move that leads to a node
struct Parent
{
	u32 node;
	u32 kid;
};

// Position with X to move
struct Node
{
	Stones stones;
	std::vector<And> kids;
	std::vector<Parent> parents;
	u32 pn = 1;
	u32 dn = 1;
	u16 win = NO_CELL;	// winning move
	u16 hint = NO_CELL; // move to try first
	State state = S_NEW;
	u8 plies = 0;
	bool busy = false;			   // in a batch now
	bool known = false;			   // solved in an earlier dump
	bool threatsExhausted = false; // the threat search has found no win
	u8 deepRuns = 0;
	u32 visits = 0;
};

// Leaf of the tree to be expanded
struct Leaf
{
	u32 node;
	int kid; // NO_KID = new node; otherwise K_PASS that became proven -> all replies, K_NULL -> its replies, K_REST -> remaining moves
};

// Buffers of a lane, kept between batches
struct Lane
{
	std::vector<Leaf> leaves;
	std::vector<Board> boards; // of the leaves
	std::vector<VcfQuery> queries;
	std::vector<VcfResult> passResults;
	std::vector<VcfResult> oWinResults;
	std::vector<VcfResult> replyResults;
	std::vector<VcfResult> warmResults;
	Vct search;
};

struct Expansion;

u64 mix64(u64 z);
double now(); // seconds

// Position of a dump key, moved to the middle of the board
Board key_board(const std::vector<Stone> &key);

struct Pns
{
	using Lock = std::lock_guard<std::mutex>;
	static constexpr size_t CPU_TABLE_SIZE = (size_t)1 << 25;

	Params params;
	Gpu &gpu;
	std::vector<Node> nodes;
	std::unordered_map<u64, u32> nodeIndex; // normal form -> node
	std::unordered_set<u64> known;			// positions with X to move solved in earlier dumps; their lines stay in those dumps
	std::vector<u64> cpuTable;				// of the threat searches on the CPU

	// Statistics
	u64 expansions = 0;
	u64 batches = 0;
	u64 indexHits = 0;
	u64 knownHits = 0;
	u64 fullQuiet = 0;
	u64 cpuRuns = 0;
	u64 replyEvals = 0;
	u64 deepRuns = 0;
	u64 deepWins = 0;
	std::atomic<u64> stageRuns[STAGE_COUNT]{};
	std::atomic<u64> stageWins[STAGE_COUNT]{};
	double selectSeconds = 0;
	double gpuSeconds = 0;
	double cpuSeconds = 0;
	double startTime = 0;

	Pns(Gpu &_gpu);

	// Static functions on positions (pns_moves.cpp)
	static u64 canon(const Stones &stones);
	static Board board(const Stones &stones);
	static void legal(const Board &b, std::vector<u16> &out, int distance);
	static void fives(const Board &b, int c, std::vector<u16> &out);
	static int potential(const Board &b, int p);
	static int feature(const Board &b, int p, int d);
	double learned_value(const Board &b, int p) const;

	// Tree (pns.cpp)
	void load_known(const std::string &file);
	u32 make_root(const std::vector<Stone> &key);
	void solve(u32 root);

	// Diagnostics (pns_report.cpp)
	void trace(u32 id, int depth, int maxDepth);
	void report(u32 root);

private:
	// Long serial threat search of a node the search keeps returning to
	struct Deep
	{
		u32 id;
		Board board;
		u64 limit;
		Outcome ok;
		u8 plies;
		u16 win;
	};
	std::deque<Deep> deepQueue;
	std::deque<Deep> deepResults;
	std::mutex deepMutex;
	std::atomic<bool> deepStop{false};
	std::vector<std::thread> deepThreads;

	// The tree is touched only under treeMutex
	std::mutex treeMutex;
	std::mutex cpuMutex;	  // one parallel CPU search at a time
	std::vector<u32> changed; // work list of propagate

	// State shared by the lanes of solve
	struct Progress
	{
		u32 root;
		double lastReport;
		double lastTrace;
		int flying = 0; // batches in work
		bool stop = false;
	};

	// Nodes
	u32 make_node(const Stones &stones, int addX, int addO, u16 hint);
	u32 make_and_root(const Stones &stones);
	void mark_won(Node &n, u8 plies, u16 win);
	bool is_undecided(u32 id) const;

	// Proof numbers
	void calc_and(And &a);
	bool recalc(u32 id);
	void keep_winning_kid(Node &n);
	void propagate(u32 id);
	void add_virtual_loss(u32 id);

	// Selection
	bool select(u32 root, Leaf &leaf);
	void make_pass_node(u32 id, int kid);
	void materialize(u32 id, int kid);
	void link(u32 parent, u32 kid);
	u16 unmap_move(u32 parent, u32 child);
	u16 sibling_hint(u32 id);

	// Deep searches
	void deep_worker();
	bool take_deep_job(Deep &job);
	void visit(u32 id);
	void harvest();

	// Main loop
	void lane_worker(int laneIndex, Progress &progress);
	bool fill_batch(Lane &lane, Progress &progress);
	void report_progress(Progress &progress, double time);

	// Expansion (pns_expand.cpp)
	void expand(Lane &lane, int laneIndex);
	void threats(int laneIndex, const std::vector<Board> &boards, const std::vector<VcfQuery> &queries, std::vector<VcfResult> &results, u32 limit, int maxDepth);
	void collect_new_leaves(Lane &lane, Expansion &e);
	void search_wins(Lane &lane, Expansion &e);
	void choose_candidates(Lane &lane, Expansion &e);
	void classify_candidates(Lane &lane, int laneIndex, Expansion &e);
	void search_replies(Lane &lane, int laneIndex, Expansion &e);
	void search_open_replies(Lane &lane, int laneIndex, Expansion &e);
	void install(Lane &lane, Expansion &e);
	void set_priors(const Board &b, Expansion &e, size_t begin, size_t end);
};
