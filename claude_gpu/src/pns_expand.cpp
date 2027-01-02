// Expansion of batches of leaves. Several lanes work at the same time, each with its own GPU stream, so that the long
// searches at the end of one batch do not leave the GPU idle.
#include "pns.h"

static constexpr int MAX_WIN_PLIES_OF_THREAT = 3; // X wins that fast after a pass: O has few replies
static constexpr double MAX_PRIOR = 200;

// Result of the search for a win of X in a new leaf
struct WinCheck
{
	Outcome ok;
	u8 plies;
	u16 win;
};

// Move of X to be examined
struct Candidate
{
	u32 leaf; // index in the batch
	u16 move;
	int kid; // existing kid of the node to be replaced, NO_KID = new move
	u8 plies;
	std::vector<u16> replies;
	bool allReplies; // examine all the legal replies
};

// Reply to a candidate, one for each query of the reply searches
struct ReplyRef
{
	u32 candidate;
	u16 move;
};

// Everything known about a batch while it goes through the steps of expand
struct Expansion
{
	std::vector<u32> newLeaves; // indices of the leaves that need a search for a win
	std::vector<WinCheck> winChecks;
	std::vector<Candidate> candidates; // ordered by leaf
	std::vector<And> moves;			   // results, one for each candidate
	std::vector<u8> hintOnly;		   // for each leaf: only the hinted move is examined
	std::vector<VcfQuery> warmQueries;
	std::vector<ReplyRef> replies;
	u64 replyEvals = 0;
	double gpuSeconds = 0;
	double cpuSeconds = 0;
};

// The same batch of searches on the GPU or, for comparison, on the CPU threads
void Pns::threats(int laneIndex, const std::vector<Board> &boards, const std::vector<VcfQuery> &queries, std::vector<VcfResult> &results, u32 limit, int maxDepth)
{
	if (!params.cpuOnly)
	{
		gpu.vct(queries, results, limit, maxDepth, laneIndex);
		return;
	}
	Lock lock(cpuMutex);
	results.resize(queries.size());
#pragma omp parallel
	{
		static thread_local Vct search;
#pragma omp for schedule(dynamic, 16)
		for (int i = 0; i < (int)queries.size(); i++)
		{
			const VcfQuery &q = queries[i];
			search.board = boards[q.pos];
			if (q.s1 != NO_CELL)
				put(search.board, q.c1, q.s1);
			if (q.s2 != NO_CELL)
				put(search.board, q.c2, q.s2);
			search.init(q.side, maxDepth, q.hint == NO_HINT ? NO_CELL : (int)q.hint);
			Outcome ok = run_search(search, cpuTable.data(), cpuTable.size() - 1, limit);
			u8 plies = ok == OUT_WIN ? search.plies[0] : 0;
			results[i] = VcfResult{NO_CELL, plies, ok, search.nodes};
		}
	}
}

void Pns::expand(Lane &lane, int laneIndex)
{
	Expansion e;
	collect_new_leaves(lane, e);
	search_wins(lane, e);
	if (!params.cpuOnly)
		gpu.set_positions(lane.boards, laneIndex);
	choose_candidates(lane, e);
	classify_candidates(lane, laneIndex, e);
	search_replies(lane, laneIndex, e);
	install(lane, e);
}

// Copies the positions of the leaves
void Pns::collect_new_leaves(Lane &lane, Expansion &e)
{
	lane.boards.resize(lane.leaves.size());
	Lock lock(treeMutex);
	for (u32 i = 0; i < lane.leaves.size(); i++)
	{
		const Node &n = nodes[lane.leaves[i].node];
		lane.boards[i] = board(n.stones);
		if (lane.leaves[i].kid == NO_KID && !n.threatsExhausted)
			e.newLeaves.push_back(i);
	}
}

// Step 1: does X already win by threats?
void Pns::search_wins(Lane &lane, Expansion &e)
{
	e.winChecks.resize(e.newLeaves.size());
	Lock lock(cpuMutex);
	double start = now();
#pragma omp parallel
	{
		static thread_local Vct search;
#pragma omp for schedule(dynamic, 1)
		for (int j = 0; j < (int)e.newLeaves.size(); j++)
		{
			search.board = lane.boards[e.newLeaves[j]];
			search.init(COLOR_X, params.winDepth);
			Outcome ok = run_search(search, cpuTable.data(), cpuTable.size() - 1, params.winLimit);
			e.winChecks[j] = {ok, search.plies[0], first_win(search)};
		}
	}
	e.cpuSeconds += now() - start;
}

// Step 2: candidate moves of the leaves
void Pns::choose_candidates(Lane &lane, Expansion &e)
{
	std::vector<u16> moves;
	std::vector<u16> fiveCells;
	e.hintOnly.assign(lane.leaves.size(), 0);
	Lock lock(treeMutex);

	// Results of step 1
	cpuRuns += e.newLeaves.size();
	for (size_t j = 0; j < e.newLeaves.size(); j++)
	{
		Node &n = nodes[lane.leaves[e.newLeaves[j]].node];
		if (n.state == S_WIN)
			continue;
		const WinCheck &check = e.winChecks[j];
		if (check.ok == OUT_WIN)
			mark_won(n, check.plies, check.win);
		else
			n.threatsExhausted = true;
	}

	for (u32 i = 0; i < lane.leaves.size(); i++)
	{
		Node &n = nodes[lane.leaves[i].node];
		if (n.state == S_WIN)
			continue;

		// A move that was put off: now all its replies are needed
		int kid = lane.leaves[i].kid;
		if (kid != NO_KID && (n.kids[kid].kind == K_NULL || n.kids[kid].kind == K_PASS))
		{
			u16 move = n.kids[kid].move;
			e.candidates.push_back({i, move, kid, 1, {}, true});
			if (n.kids[kid].kind == K_PASS)
			{
				e.warmQueries.push_back({i, move, NO_CELL, COLOR_X, 0, COLOR_X, 0, NO_HINT});
				fullQuiet++;
			}
			continue;
		}

		// Fours of O leave one move or none
		fives(lane.boards[i], COLOR_O, fiveCells);
		if (fiveCells.size() > 1)
		{
			n.state = S_LOST;
			n.pn = INF;
			n.dn = 0;
			n.kids.clear();
			continue;
		}
		if (fiveCells.size() == 1)
			moves = fiveCells;
		else
			legal(lane.boards[i], moves, params.moveDistance);

		// A new node with a hint starts with the hinted move alone
		if (kid == NO_KID && fiveCells.empty())
		{
			if (n.hint == NO_CELL && params.siblingHints)
				n.hint = sibling_hint(lane.leaves[i].node);
			if (n.hint != NO_CELL && std::find(moves.begin(), moves.end(), n.hint) != moves.end())
			{
				moves.assign(1, n.hint);
				e.hintOnly[i] = 1;
			}
		}
		for (u16 m : moves)
		{
			bool isDone = kid != NO_KID && m == n.hint;
			if (inside(m) && !isDone)
				e.candidates.push_back({i, m, NO_KID, 1, {}, false});
		}
	}
}

// Step 3: is the move a threat (X wins if O passes)? does O win by threats after it?
void Pns::classify_candidates(Lane &lane, int laneIndex, Expansion &e)
{
	std::vector<u32> newMoves; // indices of the candidates, one for each query
	lane.queries.clear();
	for (u32 i = 0; i < e.candidates.size(); i++)
		if (e.candidates[i].kid == NO_KID)
		{
			newMoves.push_back(i);
			lane.queries.push_back({e.candidates[i].leaf, e.candidates[i].move, NO_CELL, COLOR_X, 0, COLOR_X, 0, NO_HINT});
		}
	double start = now();
	threats(laneIndex, lane.boards, lane.queries, lane.passResults, params.passLimit, params.maxDepth);
	for (VcfQuery &q : lane.queries)
		q.side = COLOR_O;
	threats(laneIndex, lane.boards, lane.queries, lane.oWinResults, params.oWinLimit, params.oWinDepth);
	e.gpuSeconds += now() - start;

	e.moves.resize(e.candidates.size());
	for (u32 j = 0; j < newMoves.size(); j++)
	{
		Candidate &c = e.candidates[newMoves[j]];
		const VcfResult &pass = lane.passResults[j];
		And &a = e.moves[newMoves[j]];
		a.move = c.move;
		a.plies = 1;
		a.kind = K_PASS;
		if (lane.oWinResults[j].ok == OUT_WIN)
		{
			a.pn = INF;
			a.dn = 0;
			continue;
		}
		if (pass.ok != OUT_WIN)
			continue;
		a.kind = K_NULL;
		a.plies = pass.plies;
		if (pass.plies <= MAX_WIN_PLIES_OF_THREAT)
		{
			// A scan of the position after the move gives all the replies that could help
			Vct &search = lane.search;
			search.board = lane.boards[c.leaf];
			put(search.board, COLOR_X, c.move);
			search.init(COLOR_X, 8);
			search.depth = 1;
			ScanResult scanned = search.scan();
			c.plies = search.plies[1];
			if (scanned == SCAN_CHILDREN)
				c.replies.assign(search.stack, search.stack + search.stackSize);
			if (scanned == SCAN_CHILDREN || scanned == SCAN_WIN)
				a.kind = K_THREAT;
		}
		else if (e.hintOnly[c.leaf])
			c.allReplies = true;
	}
}

// Step 4: which replies do the threat searches refute?
void Pns::search_replies(Lane &lane, int laneIndex, Expansion &e)
{
	// One query for each reply
	lane.queries.clear();
	for (u32 i = 0; i < e.candidates.size(); i++)
	{
		Candidate &c = e.candidates[i];
		And &a = e.moves[i];
		if (c.allReplies)
		{
			Board b = lane.boards[c.leaf];
			put(b, COLOR_X, c.move);
			legal(b, c.replies, ANY_DISTANCE);
			c.plies = 1;
			a.move = c.move;
			a.kind = K_THREAT;
			e.replyEvals++;
		}
		if (a.kind != K_THREAT)
			continue;
		a.plies = c.plies;
		for (u16 r : c.replies)
		{
			e.replies.push_back({i, r});
			lane.queries.push_back({c.leaf, c.move, r, COLOR_X, COLOR_O, COLOR_X, 0, r});
		}
	}

	double start = now();
	u32 limit = params.replyLimit;
	if (!e.warmQueries.empty())
	{
		// fills the table with the refutation of the pass, replies reuse its moves
		threats(laneIndex, lane.boards, e.warmQueries, lane.warmResults, params.warmLimit, params.maxDepth);
		limit = params.warmReplyLimit;
	}
	threats(laneIndex, lane.boards, lane.queries, lane.replyResults, limit, params.maxDepth);
	e.gpuSeconds += now() - start;
	search_open_replies(lane, laneIndex, e);

	// The replies that are left go into the tree
	for (size_t k = 0; k < e.replies.size(); k++)
	{
		And &a = e.moves[e.replies[k].candidate];
		const VcfResult &result = lane.replyResults[k];
		if (result.ok == OUT_WIN)
			a.plies = std::max<int>(a.plies, result.plies + 1);
		else
			a.replies.push_back({e.replies[k].move, result.ok, 0});
	}
}

// Quiet moves with few replies left get longer searches of exactly those replies: the count left at a large budget tells good moves from bad ones
void Pns::search_open_replies(Lane &lane, int laneIndex, Expansion &e)
{
	for (int stage = 0; stage < STAGE_COUNT; stage++)
	{
		u32 limit = params.stageLimit[stage];
		if (!limit)
			continue;

		// Open replies of each candidate
		std::vector<u32> open(e.candidates.size(), 0);
		for (size_t k = 0; k < e.replies.size(); k++)
			if (lane.replyResults[k].ok != OUT_WIN)
				open[e.replies[k].candidate]++;

		// Repeat the searches that hit the limit
		std::vector<u32> repeated;
		std::vector<VcfQuery> queries;
		std::vector<VcfResult> results;
		for (size_t k = 0; k < e.replies.size(); k++)
		{
			u32 candidate = e.replies[k].candidate;
			if (e.candidates[candidate].allReplies && lane.replyResults[k].ok == OUT_LIMIT && open[candidate] <= params.stageReplies[stage])
			{
				repeated.push_back((u32)k);
				queries.push_back(lane.queries[k]);
			}
		}
		if (queries.empty())
			continue;
		double start = now();
		threats(laneIndex, lane.boards, queries, results, limit, params.maxDepth);
		e.gpuSeconds += now() - start;
		stageRuns[stage] += queries.size();
		for (size_t k = 0; k < repeated.size(); k++)
		{
			stageWins[stage] += results[k].ok == OUT_WIN;
			if (results[k].ok != OUT_LIMIT)
				lane.replyResults[repeated[k]] = results[k];
		}
	}
}

// Orders the quiet moves among the candidates [begin, end) of one leaf
void Pns::set_priors(const Board &b, Expansion &e, size_t begin, size_t end)
{
	std::vector<And> &moves = e.moves;
	if (params.weights.size())
	{
		// Learned order: distance to the best value
		double best = -1e9;
		std::vector<double> values(end - begin);
		for (size_t i = begin; i < end; i++)
			if (moves[i].kind == K_PASS)
			{
				values[i - begin] = learned_value(b, moves[i].move);
				if (moves[i].dn)
					best = std::max(best, values[i - begin]);
			}
		for (size_t i = begin; i < end; i++)
			if (moves[i].kind == K_PASS)
				moves[i].prior = (u16)std::min(MAX_PRIOR, std::max(0.0, params.priorScale * (best - values[i - begin])));
	}
	else if (params.rankStep)
	{
		// Static order: place in the sorted list
		std::vector<std::pair<int, size_t>> order;
		for (size_t i = begin; i < end; i++)
			if (moves[i].kind == K_PASS)
				order.push_back({-potential(b, moves[i].move), i});
		std::sort(order.begin(), order.end());
		for (size_t place = 0; place < order.size(); place++)
			moves[order[place].second].prior = (u16)(place * params.rankStep / 10);
	}
}

// Step 5: puts the results into the tree
void Pns::install(Lane &lane, Expansion &e)
{
	Lock lock(treeMutex);
	replyEvals += e.replyEvals;
	gpuSeconds += e.gpuSeconds;
	cpuSeconds += e.cpuSeconds;

	// Take back the virtual losses of new nodes
	for (const Leaf &leaf : lane.leaves)
	{
		Node &n = nodes[leaf.node];
		n.busy = false;
		if (n.state == S_NEW)
		{
			n.pn = 1;
			n.dn = 1;
		}
	}

	size_t end = 0;
	for (u32 i = 0; i < lane.leaves.size(); i++)
	{
		// Candidates of this leaf
		size_t begin = end;
		while (end < e.candidates.size() && e.candidates[end].leaf == i)
			end++;
		u32 id = lane.leaves[i].node;
		int kid = lane.leaves[i].kid;
		Node &n = nodes[id];
		if (n.state == S_WIN || n.state == S_LOST)
			continue;

		// A move that was put off is replaced by its result
		if (kid != NO_KID && (n.kids[kid].kind == K_NULL || n.kids[kid].kind == K_PASS))
		{
			And &a = n.kids[kid];
			bool isPass = a.kind == K_PASS;
			u16 passWin = isPass ? unmap_move(id, a.replies[0].child) : NO_CELL;
			a = std::move(e.moves[begin]);
			a.passWin = passWin;
			if (isPass)
				a.kind = K_FULL;
			calc_and(a);
			recalc(id);
			continue;
		}

		// Add the moves that are not refuted
		n.state = S_OPEN;
		if (kid != NO_KID)
		{
			// the placeholder has done its work
			n.kids[kid].kind = K_REST;
			n.kids[kid].dn = 0;
			n.kids[kid].pn = INF;
		}
		set_priors(lane.boards[i], e, begin, end);
		for (size_t j = begin; j < end; j++)
		{
			And &a = e.moves[j];
			if (a.dn == 0)
				continue;
			calc_and(a);
			if (a.dn)
				n.kids.push_back(std::move(a));
		}
		if (e.hintOnly[i])
		{
			And rest;
			rest.kind = K_REST;
			rest.pn = params.restCost;
			rest.dn = 1;
			n.kids.push_back(rest);
		}
		n.kids.shrink_to_fit();
		n.dn = ~0u; // impossible value: the node counts as changed
		recalc(id);
	}
	expansions += lane.leaves.size();
	batches++;
	for (const Leaf &leaf : lane.leaves)
		propagate(leaf.node);
}
