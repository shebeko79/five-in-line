// The tree of the proof-number search: nodes, proof numbers, selection of leaves, the main loop
#include "pns.h"
#include <chrono>
#include <memory>

static constexpr size_t RESERVED_NODES = 1 << 20;
static constexpr int KNOWN_PLIES = 20;						 // stands for the unknown length of a win from an earlier dump
static constexpr int MAX_SPAN = BOARD_SIZE - 2 * MARGIN - 1; // of a position that fits into the window
static constexpr int MAX_PLIES = 250;
static constexpr int DEEP_MAX_DEPTH = 28;
static constexpr int DEEP_MAX_RUNS = 3;	   // for one node
static constexpr double REPORT_PERIOD = 5; // seconds
static constexpr double TRACE_PERIOD = 600;

Pns::Pns(Gpu &_gpu) : gpu(_gpu)
{
	nodes.reserve(RESERVED_NODES);
}

// ---------------------------------------------------------------- nodes

// Reads the positions with X to move that earlier proofs have solved
void Pns::load_known(const std::string &file)
{
	std::ifstream f(file);
	std::string line;
	size_t before = known.size();
	while (std::getline(f, line))
	{
		Record r = parse_record(line);
		if (r.key.size() % 2 || r.tree.size() != 1 || r.tree[0].value != TREE_WIN)
			continue;
		Stones stones;
		for (const Stone &s : r.key)
			stones[s.c].push_back((u16)cell(s.x, s.y));
		if (stones[COLOR_X].size() == stones[COLOR_O].size())
			known.insert(canon(stones));
	}
	printf("known %s: %zu positions\n", file.c_str(), known.size() - before);
}

void Pns::mark_won(Node &n, u8 plies, u16 win)
{
	n.state = S_WIN;
	n.pn = 0;
	n.dn = INF;
	n.plies = plies;
	n.win = win;
	n.kids.clear();
}

bool Pns::is_undecided(u32 id) const
{
	return nodes[id].state == S_NEW || nodes[id].state == S_OPEN;
}

// Node of the position with up to two more stones (NO_CELL = none). May move `nodes`, so that references to nodes become invalid.
u32 Pns::make_node(const Stones &from, int addX, int addO, u16 hint)
{
	Stones stones = {from[COLOR_X], from[COLOR_O]};
	if (addX != NO_CELL)
		stones[COLOR_X].push_back((u16)addX);
	if (addO != NO_CELL)
		stones[COLOR_O].push_back((u16)addO);

	// Is there such a node already?
	u64 h = canon(stones);
	auto it = nodeIndex.find(h);
	if (it != nodeIndex.end())
	{
		indexHits++;
		return it->second;
	}

	// Move the stones to the middle of the board
	Box box;
	for (const std::vector<u16> &list : stones)
		for (u16 p : list)
			box.add(cell_x(p), cell_y(p));
	int shift = box.shift_x() + box.shift_y() * BOARD_SIZE;
	for (std::vector<u16> &list : stones)
		for (u16 &p : list)
			p = (u16)(p + shift);

	u32 id = (u32)nodes.size();
	nodes.emplace_back();
	Node &n = nodes.back();
	n.stones[COLOR_X] = std::move(stones[COLOR_X]);
	n.stones[COLOR_O] = std::move(stones[COLOR_O]);
	if (hint != NO_CELL && hint != addO && hint != addX)
		n.hint = (u16)(hint + shift);
	if (known.count(h))
	{
		n.state = S_WIN;
		n.pn = 0;
		n.dn = INF;
		n.plies = KNOWN_PLIES;
		n.known = true;
		knownHits++;
	}
	else if (box.maxX - box.minX > MAX_SPAN || box.maxY - box.minY > MAX_SPAN)
	{
		// leaves the window: give up on it, never claimed as a win
		n.state = S_LOST;
		n.pn = INF;
		n.dn = 0;
	}
	nodeIndex.emplace(h, id);
	return id;
}

// O to move: a synthetic root whose only kid holds all the replies
u32 Pns::make_and_root(const Stones &stones)
{
	u32 id = (u32)nodes.size();
	nodes.emplace_back();
	Node &n = nodes.back();
	n.stones[COLOR_X] = stones[COLOR_X];
	n.stones[COLOR_O] = stones[COLOR_O];
	std::vector<u16> moves;
	legal(board(stones), moves, ANY_DISTANCE);
	And a;
	a.kind = K_FULL;
	a.plies = 1;
	for (u16 m : moves)
		a.replies.push_back({m, OUT_LIMIT, 0});
	n.kids.push_back(a);
	n.state = S_OPEN;
	calc_and(n.kids[0]);
	recalc(id);
	return id;
}

u32 Pns::make_root(const std::vector<Stone> &key)
{
	Box box = bounding_box(key);
	Stones stones;
	for (const Stone &s : key)
		stones[s.c].push_back((u16)cell(s.x + box.shift_x(), s.y + box.shift_y()));
	if (key.size() % 2)
		return make_and_root(stones);
	return make_node(stones, NO_CELL, NO_CELL, NO_CELL);
}

// ---------------------------------------------------------------- proof numbers

// Proof numbers of a move from the nodes of its replies
void Pns::calc_and(And &a)
{
	// Moves without nodes have fixed numbers
	if (a.kind == K_REST)
		return;
	if (a.kind == K_NULL)
	{
		a.pn = params.nullCost + a.plies / 4;
		a.dn = 1;
		return;
	}
	if (a.kind == K_PASS && a.replies.empty())
	{
		a.pn = 1 + params.quietCost + a.prior;
		a.dn = 1;
		return;
	}
	if (!a.made && a.replies.size())
	{
		a.pn = (u32)a.replies.size();
		a.dn = 1;
		return;
	}
	if (a.replies.empty())
	{
		// all the replies are refuted, or the move does not work (plies == 0)
		a.pn = a.plies ? 0 : INF;
		a.dn = a.plies ? INF : 0;
		return;
	}

	// Sum over the replies
	u64 pn = 0;
	if (a.kind == K_THREAT)
		pn = a.plies == 2 ? params.fourCost : params.threatCost;
	u32 dn = INF;
	for (const Reply &r : a.replies)
	{
		const Node &child = nodes[r.child];
		pn += child.pn;
		dn = std::min(dn, child.dn);
	}
	if (dn == INF)
		pn = 0;
	if (dn == 0)
		pn = INF;

	// A proven pass does not prove the move yet
	if (a.kind == K_PASS && dn)
	{
		if (pn == 0)
			dn = 1;
		pn += params.quietCost + a.prior;
	}
	a.pn = (u32)std::min<u64>(pn, INF);
	a.dn = dn;
}

// The node is proven: finds the shortest win and drops the other moves
void Pns::keep_winning_kid(Node &n)
{
	int bestPlies = 999;
	size_t bestKid = 0;
	for (size_t i = 0; i < n.kids.size(); i++)
	{
		And &a = n.kids[i];
		if (a.pn)
			continue;
		int plies = a.plies;
		for (const Reply &r : a.replies)
			plies = std::max(plies, nodes[r.child].plies + 1);
		a.plies = (u8)std::min(plies, MAX_PLIES);
		if (plies < bestPlies)
		{
			bestPlies = plies;
			n.win = a.move;
			bestKid = i;
		}
	}
	n.plies = (u8)std::min(bestPlies + 1, MAX_PLIES + 1);

	// only the winning move is needed from now on; stale kid indices are guarded by the state
	std::vector<And> kept;
	kept.push_back(std::move(n.kids[bestKid]));
	n.kids.swap(kept);
}

// Recomputes the node from the stored values of kids, returns true if changed
bool Pns::recalc(u32 id)
{
	Node &n = nodes[id];
	if (n.state != S_OPEN)
		return false;
	u32 pn = INF;
	u32 maxDn = 0;
	u32 alive = 0;
	for (const And &a : n.kids)
	{
		pn = std::min(pn, a.pn);
		if (a.dn)
		{
			maxDn = std::max(maxDn, a.dn);
			alive++;
		}
	}
	u64 dn = 0;
	if (maxDn)
		dn = maxDn + (alive - 1) * params.aliveCost;

	if (pn == 0)
	{
		keep_winning_kid(n);
		n.state = S_WIN;
		dn = INF;
	}
	else if (dn == 0)
	{
		n.state = S_LOST;
		pn = INF;
	}
	u32 newDn = (u32)std::min<u64>(dn, INF);
	bool isChanged = n.pn != pn || n.dn != newDn;
	n.pn = pn;
	n.dn = newDn;
	return isChanged;
}

// Carries the new numbers of a node up the tree
void Pns::propagate(u32 id)
{
	changed.assign(1, id);
	while (!changed.empty())
	{
		u32 i = changed.back();
		changed.pop_back();
		size_t count = nodes[i].parents.size();
		for (size_t k = 0; k < count; k++)
		{
			Parent p = nodes[i].parents[k];
			Node &parent = nodes[p.node];
			if (parent.state != S_OPEN)
				continue;
			calc_and(parent.kids[p.kid]);
			if (recalc(p.node))
				changed.push_back(p.node);
		}
	}
}

// Makes a node that is in work less attractive, so that the next descents go elsewhere
void Pns::add_virtual_loss(u32 id)
{
	Node &n = nodes[id];
	n.pn = std::min(n.pn + params.virtualLoss, INF - 1);
	n.dn = std::min(n.dn + params.virtualLoss, INF - 1);
	propagate(id);
}

// ---------------------------------------------------------------- deep searches
// Long serial threat searches for the nodes the search keeps returning to; they run on spare CPU threads while the GPU is busy

bool Pns::take_deep_job(Deep &job)
{
	Lock lock(deepMutex);
	if (deepQueue.empty())
		return false;
	if (params.deepLifo)
	{
		job = deepQueue.back();
		deepQueue.pop_back();
	}
	else
	{
		job = deepQueue.front();
		deepQueue.pop_front();
	}
	return true;
}

void Pns::deep_worker()
{
	std::unique_ptr<Vct> search(new Vct);
	while (!deepStop)
	{
		Deep job;
		if (!take_deep_job(job))
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
			continue;
		}
		search->board = job.board;
		search->init(COLOR_X, DEEP_MAX_DEPTH);
		u64 steps = 0;
		while ((job.ok = search->step(cpuTable.data(), cpuTable.size() - 1)) == OUT_RUNNING)
			if (++steps >= job.limit || deepStop)
			{
				job.ok = OUT_LIMIT;
				break;
			}
		job.plies = search->plies[0];
		job.win = first_win(*search);
		Lock lock(deepMutex);
		deepResults.push_back(job);
	}
}

// Counts the visits of a node and orders deep searches: each next one is 8 times longer and needs 16 times more visits
void Pns::visit(u32 id)
{
	Node &n = nodes[id];
	n.visits++;
	if (!params.deepWorkers || n.state != S_OPEN || !n.threatsExhausted || n.deepRuns >= DEEP_MAX_RUNS)
		return;
	if (n.visits < (params.deepVisits << (n.deepRuns * 4)))
		return;
	Deep job;
	job.id = id;
	job.board = board(n.stones);
	job.limit = params.deepLimit << (n.deepRuns * 3);
	n.deepRuns++;
	deepRuns++;
	Lock lock(deepMutex);
	deepQueue.push_back(job);
}

// Takes the wins found by the deep searches into the tree
void Pns::harvest()
{
	std::deque<Deep> results;
	{
		Lock lock(deepMutex);
		results.swap(deepResults);
		auto isDecided = [this](const Deep &job)
		{ return nodes[job.id].state != S_OPEN; };
		deepQueue.erase(std::remove_if(deepQueue.begin(), deepQueue.end(), isDecided), deepQueue.end());
	}
	for (const Deep &job : results)
	{
		Node &n = nodes[job.id];
		if (job.ok != OUT_WIN || n.state != S_OPEN)
			continue;
		deepWins++;
		mark_won(n, job.plies, job.win);
		propagate(job.id);
	}
}

// ---------------------------------------------------------------- selection

// Walks down from the root to the most promising leaf. false: this descent has found nothing to expand
bool Pns::select(u32 root, Leaf &leaf)
{
	u32 id = root;
	for (;;)
	{
		Node &n = nodes[id];
		if (n.busy)
		{
			add_virtual_loss(id);
			return false;
		}
		if (n.state == S_NEW)
		{
			leaf = {id, NO_KID};
			return true;
		}
		if (n.state != S_OPEN)
			return false;

		// The move with the smallest proof number
		int best = NO_KID;
		for (int i = 0; i < (int)n.kids.size(); i++)
			if (n.kids[i].dn && (best == NO_KID || n.kids[i].pn < n.kids[best].pn))
				best = i;
		if (best == NO_KID)
			return false;
		And &a = n.kids[best];
		if (a.kind == K_REST || a.kind == K_NULL)
		{
			leaf = {id, best};
			return true;
		}

		// Nodes of the replies are created on the first visit
		if (a.kind == K_PASS && a.replies.empty())
		{
			make_pass_node(id, best);
			return false;
		}
		visit(id);
		if (!a.made)
		{
			materialize(id, best);
			if (nodes[id].state != S_OPEN)
				return false;
			continue;
		}
		if (a.kind == K_PASS && nodes[a.replies[0].child].state == S_WIN)
		{
			leaf = {id, best};
			return true;
		}

		// The reply with the smallest disproof number, then with the largest proof number
		u32 next = NO_NODE;
		u32 nextDn = 0;
		u32 nextPn = 0;
		for (const Reply &r : a.replies)
		{
			const Node &child = nodes[r.child];
			if (child.state == S_WIN)
				continue;
			if (next == NO_NODE || child.dn < nextDn || (child.dn == nextDn && child.pn > nextPn))
			{
				next = r.child;
				nextDn = child.dn;
				nextPn = child.pn;
			}
		}
		if (next == NO_NODE)
			return false;
		id = next;
	}
}

// Creates the position after a quiet move and a pass of O
void Pns::make_pass_node(u32 id, int kid)
{
	u32 child = make_node(nodes[id].stones, nodes[id].kids[kid].move, NO_CELL, NO_CELL);
	And &a = nodes[id].kids[kid];
	a.replies.push_back({NO_CELL, OUT_FAIL, child});
	a.made = true;
	nodes[child].parents.push_back({id, (u32)kid});
	calc_and(a);
	if (recalc(id))
		propagate(id);
}

// Creates the nodes of all the replies to a move
void Pns::materialize(u32 id, int kid)
{
	Stones stones = {nodes[id].stones[COLOR_X], nodes[id].stones[COLOR_O]};
	size_t count = nodes[id].kids[kid].replies.size();
	u16 move = nodes[id].kids[kid].move;
	u16 hint = nodes[id].kids[kid].passWin;
	for (size_t j = 0; j < count; j++)
	{
		u32 child = make_node(stones, move, nodes[id].kids[kid].replies[j].move, hint);
		Reply &r = nodes[id].kids[kid].replies[j];
		r.child = child;
		if (nodes[child].state == S_NEW && r.result == OUT_FAIL)
			nodes[child].threatsExhausted = true;
	}
	nodes[id].kids[kid].made = true;
	link(id, kid);
	calc_and(nodes[id].kids[kid]);
	if (recalc(id))
		propagate(id);
}

void Pns::link(u32 parent, u32 kid)
{
	for (const Reply &r : nodes[parent].kids[kid].replies)
		nodes[r.child].parents.push_back({parent, kid});
}

// Winning move of the child expressed in the frame of its parent; NO_CELL if the frames are not a plain shift of each other
u16 Pns::unmap_move(u32 parent, u32 child)
{
	const Node &p = nodes[parent];
	const Node &c = nodes[child];
	if (c.win >= CELL_COUNT || p.stones[COLOR_X].empty())
		return NO_CELL;
	if (c.stones[COLOR_X].size() < p.stones[COLOR_X].size() || c.stones[COLOR_O].size() < p.stones[COLOR_O].size())
		return NO_CELL;
	int shift = (int)c.stones[COLOR_X][0] - (int)p.stones[COLOR_X][0];
	for (int k = 0; k < 2; k++)
		for (size_t j = 0; j < p.stones[k].size(); j++)
			if ((int)c.stones[k][j] - (int)p.stones[k][j] != shift)
				return NO_CELL;
	int move = (int)c.win - shift;
	if (move < 0 || move >= CELL_COUNT)
		return NO_CELL;
	return (u16)move;
}

// Winning reply that worked against a sibling defence
u16 Pns::sibling_hint(u32 id)
{
	const Node &n = nodes[id];
	if (n.parents.empty())
		return NO_CELL;
	Parent link = n.parents[0];
	const Node &parent = nodes[link.node];
	if (parent.state != S_OPEN)
		return NO_CELL;
	const And &a = parent.kids[link.kid];
	if (a.kind == K_PASS)
		return NO_CELL;

	// The longest win among the siblings, in the frame of the parent
	int bestPlies = -1;
	u16 bestMove = NO_CELL;
	for (const Reply &r : a.replies)
		if (r.child != id && nodes[r.child].state == S_WIN && nodes[r.child].plies > bestPlies)
		{
			u16 move = unmap_move(link.node, r.child);
			if (move != NO_CELL)
			{
				bestPlies = nodes[r.child].plies;
				bestMove = move;
			}
		}
	if (bestMove == NO_CELL)
		return NO_CELL;

	// Carry it over to the frame of this node
	const std::vector<u16> &own = n.stones[COLOR_X];
	const std::vector<u16> &parents = parent.stones[COLOR_X];
	int shift = (int)own[0] - (int)parents[0];
	if (parents.size() > own.size() || (own.back() == own[0] && own.size() > 1))
		return NO_CELL;
	for (size_t j = 0; j < parents.size(); j++)
		if ((int)own[j] - (int)parents[j] != shift)
			return NO_CELL;
	int move = (int)bestMove + shift;
	if (move < 0 || move >= CELL_COUNT)
		return NO_CELL;
	return (u16)move;
}

// ---------------------------------------------------------------- main loop

void Pns::report_progress(Progress &progress, double time)
{
	if (!params.verbose || time - progress.lastReport <= REPORT_PERIOD)
		return;
	progress.lastReport = time;
	report(progress.root);
	if (time - progress.lastTrace > TRACE_PERIOD)
	{
		progress.lastTrace = time;
		trace(progress.root, 0, 1);
		fflush(stdout);
	}
}

// Selects the leaves of the next batch. false: the search is over
bool Pns::fill_batch(Lane &lane, Progress &progress)
{
	Lock lock(treeMutex);
	double time = now();
	harvest();
	if (progress.stop || !is_undecided(progress.root) || time - startTime > params.timeLimit)
	{
		progress.stop = true;
		return false;
	}
	report_progress(progress, time);

	lane.leaves.clear();
	u32 misses = 0;
	while (lane.leaves.size() < params.batch && misses < params.maxMisses)
	{
		Leaf leaf;
		if (!select(progress.root, leaf))
		{
			misses++;
			if (!is_undecided(progress.root))
				break;
			continue;
		}
		misses = 0;
		lane.leaves.push_back(leaf);
		nodes[leaf.node].busy = true;
		add_virtual_loss(leaf.node);
	}
	selectSeconds += now() - time;

	if (!lane.leaves.empty())
		progress.flying++;
	else if (!progress.flying)
	{
		if (params.verbose)
			puts("no leaves");
		progress.stop = true;
		return false;
	}
	return true;
}

void Pns::lane_worker(int laneIndex, Progress &progress)
{
	std::unique_ptr<Lane> lane(new Lane);
	while (fill_batch(*lane, progress))
	{
		if (lane->leaves.empty())
		{
			// everything worth expanding is in the batches of the other lanes
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
			continue;
		}
		expand(*lane, laneIndex);
		Lock lock(treeMutex);
		progress.flying--;
	}
}

// Runs until the root is decided or the time is over
void Pns::solve(u32 root)
{
	startTime = now();
	Progress progress;
	progress.root = root;
	progress.lastReport = startTime;
	progress.lastTrace = startTime;
	if (cpuTable.empty())
		cpuTable.assign(CPU_TABLE_SIZE, 0);

	deepStop = false;
	for (u32 i = 0; i < params.deepWorkers; i++)
		deepThreads.emplace_back([this]
								 { deep_worker(); });

	std::vector<std::thread> laneThreads;
	u32 laneCount = std::max(1u, std::min<u32>(params.lanes, Gpu::LANES));
	for (u32 i = 0; i < laneCount; i++)
		laneThreads.emplace_back([this, i, &progress]
								 { lane_worker((int)i, progress); });
	for (std::thread &t : laneThreads)
		t.join();

	deepStop = true;
	for (std::thread &t : deepThreads)
		t.join();
	deepThreads.clear();
}
