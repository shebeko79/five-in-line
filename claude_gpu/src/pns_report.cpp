// Progress and diagnostics of the search. tools/drive.py parses this output.
#include "pns.h"

static constexpr int TRACE_MOVES = 8;		 // moves printed for a node
static constexpr int TRACE_REPLY_MOVES = 4;	 // moves of the root printed with their open replies...
static constexpr int TRACE_MAX_REPLIES = 12; // ...if there are not more of them

static char stone_char(const Board &b, int p)
{
	if (has(b, COLOR_X, p))
		return 'X';
	if (has(b, COLOR_O, p))
		return 'O';
	return '.';
}

static std::string stones_text(const Stones &stones)
{
	std::string text;
	for (int c = 0; c < 2; c++)
		for (u16 p : stones[c])
		{
			char s[16];
			snprintf(s, sizeof(s), " %c%d,%d", c == COLOR_X ? 'X' : 'O', cell_x(p), cell_y(p));
			text += s;
		}
	return text;
}

// Most expensive open defences and the best attacking moves against them
void Pns::trace(u32 id, int depth, int maxDepth)
{
	Node &n = nodes[id];
	std::string pad(depth * 2, ' ');
	Box box;
	for (const std::vector<u16> &list : n.stones)
		for (u16 p : list)
			box.add(cell_x(p), cell_y(p));

	// The node and its picture
	Board b = board(n.stones);
	printf("%snode %u pn=%u state=%d vct=%d kids=%zu\n", pad.c_str(), id, n.pn, n.state, n.threatsExhausted ? 2 : 0, n.kids.size());
	for (int y = box.minY; y <= box.maxY; y++)
	{
		printf("%s", pad.c_str());
		for (int x = box.minX; x <= box.maxX; x++)
			putchar(stone_char(b, cell(x, y)));
		puts("");
	}
	if (depth >= maxDepth)
		return;

	// Moves that are still possible, the best first
	std::vector<int> order;
	for (int i = 0; i < (int)n.kids.size(); i++)
		if (n.kids[i].dn)
			order.push_back(i);
	std::sort(order.begin(), order.end(), [&](int i, int j)
			  { return n.kids[i].pn < n.kids[j].pn; });
	int kinds[KIND_COUNT] = {};
	for (int i : order)
		kinds[n.kids[i].kind]++;
	printf("%s threat=%d pass=%d full=%d rest=%d null=%d\n", pad.c_str(), kinds[K_THREAT], kinds[K_PASS], kinds[K_FULL], kinds[K_REST], kinds[K_NULL]);

	for (int j = 0; j < (int)order.size() && j < TRACE_MOVES; j++)
	{
		And &a = n.kids[order[j]];
		int open = 0;
		for (const Reply &r : a.replies)
			if (a.made && nodes[r.child].state != S_WIN)
				open++;
		printf("%s  (%d,%d) kind=%d pn=%u n=%d reps=%zu open=%d made=%d\n", pad.c_str(), cell_x(a.move) - box.minX, cell_y(a.move) - box.minY, a.kind, a.pn, a.plies, a.replies.size(), open, a.made);

		// Open replies to the best moves of the root
		if (depth || j >= TRACE_REPLY_MOVES || !a.made || open > TRACE_MAX_REPLIES)
			continue;
		for (const Reply &r : a.replies)
		{
			Node &child = nodes[r.child];
			if (child.state != S_WIN)
				printf("     open%s pn=%u dn=%u visits=%u kids=%zu\n", stones_text(child.stones).c_str(), child.pn, child.dn, child.visits, child.kids.size());
		}
	}

	// Go down into the open replies to the best move
	if (order.empty())
		return;
	And &best = n.kids[order[0]];
	if (!best.made)
		return;
	int maxReplies = depth ? 1 : 3;
	int count = 0;
	for (const Reply &r : best.replies)
		if (nodes[r.child].state != S_WIN && count++ < maxReplies)
			trace(r.child, depth + 1, maxDepth);
}

void Pns::report(u32 root)
{
	typedef unsigned long long ull;
	double elapsed = now() - startTime;
	Node &r = nodes[root];
	printf("t=%.1f state=%d pn=%u dn=%u n=%d nodes=%zu exp=%llu batches=%llu quietfull=%llu", elapsed, r.state, r.pn, r.dn, r.plies, nodes.size(), (ull)expansions, (ull)batches, (ull)fullQuiet);
	printf(" | gpu %.1fs %.1fMn/s %.2fM vcf, %.0f exp/s slices %.0f/s live %.0f", gpu.seconds, gpu.nodes / 1e6 / gpu.seconds, gpu.queries / 1e6, expansions / elapsed, gpu.slices / elapsed, (double)gpu.busySum / std::max<u64>(1, gpu.slices));
	printf(" sel %.1f gpuT %.1f cpuT %.1f cpuRuns %llu replyEv %llu deep %llu won %llu", selectSeconds, gpuSeconds, cpuSeconds, (ull)cpuRuns, (ull)replyEvals, (ull)deepRuns, (ull)deepWins);
	printf(" stage %llu:%llu %llu:%llu\n", (ull)stageRuns[0], (ull)stageWins[0], (ull)stageRuns[1], (ull)stageWins[1]);
	fflush(stdout);
}
