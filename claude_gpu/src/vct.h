// VCT: depth-first search over continuous threats (fours and open threes) of the attacker.
// Runs as a flat state machine, one board scan per step, so that GPU threads stay in lockstep.
#pragma once
#include "vcf.h"

constexpr int VCT_MAX_DEPTH = 40;
constexpr int VCT_STACK_SIZE = 448;
constexpr int VCT_START_DEPTH = 4; // the depth limit grows from here by VCT_DEPTH_STEP
constexpr int VCT_DEPTH_STEP = 2;
constexpr int MAX_PAIRS = 40;

// Empty cells of the windows that hold three stones of one colour: a stone on one cell of the pair threatens a five on the other
struct Pairs
{
	u16 a[MAX_PAIRS];
	u16 b[MAX_PAIRS];
	int count;
	bool overflow;

	// Every pair is seen from both sides, side = 0..2*count-1
	HD int move(int side) const { return side & 1 ? b[side >> 1] : a[side >> 1]; }
	HD int completion(int side) const { return side & 1 ? a[side >> 1] : b[side >> 1]; }
};

// Result of a scan of one node
enum ScanResult
{
	SCAN_FAIL = 0,	   // the attacker fails within the depth limit
	SCAN_WIN = 1,	   // the attacker wins
	SCAN_CHILDREN = 2, // the moves to try have been pushed
	SCAN_DEAD = 3,	   // the attacker fails whatever the depth is
};

// What a scan of the board finds, from the point of view of the side to move
struct BoardScan
{
	int firstRow;
	int lastRow;
	int block; // the cell that stops the four of the opponent, -1 = none
	bool lost; // the opponent has two different fives to complete
	u32 won;   // the side to move can complete a five
	Pairs own;
	Pairs other;
};

struct Vct
{
	Board board;
	u16 stack[VCT_STACK_SIZE]; // moves to try, of all the nodes of the current line
	u16 moves[VCT_MAX_DEPTH + 1];
	u16 stackBase[VCT_MAX_DEPTH + 2];
	u8 plies[VCT_MAX_DEPTH + 2];  // length of the win
	u8 cutoff[VCT_MAX_DEPTH + 2]; // some child failed only because of the depth limit
	int stackSize;
	int depth;
	int depthLimit; // of the current deepening iteration
	int topDepth;	// of the whole search
	int attacker;
	int minRow; // rows that hold stones
	int maxRow;
	u32 nodes;
	u64 hash;
	u64 nullHash;
	u16 firstWin; // winning first move
	u16 nullReply;
	u32 oneWindow[BOARD_SIZE];	// cells that make a three in at least one window
	u32 twoWindows[BOARD_SIZE]; // ... in at least two windows

	HD static u64 zobrist(int c, int p)
	{
		u32 k = (u32)(c * CELL_COUNT + p + 1);
		return (u64)mix(k * HASH_MULTIPLIER) << 32 | mix(k * 0x7FEB352Du + 77);
	}

	HD void play(int c, int p)
	{
		put(board, c, p);
		hash += zobrist(c, p);
		int y = cell_y(p);
		if (y < minRow)
			minRow = y;
		if (y > maxRow)
			maxRow = y;
	}

	HD void undo(int c, int p)
	{
		del(board, c, p);
		hash -= zobrist(c, p);
	}

	// Side to move; the attacker moves at even depths
	HD int side_to_move(int d) const { return d & 1 ? attacker ^ 1 : attacker; }

	// _nullReply: defender stone that was added to an already searched position (its table entries give move hints), NO_CELL = none
	HD void init(int _attacker, int _topDepth, int _nullReply = NO_CELL)
	{
		attacker = _attacker;
		topDepth = _topDepth;
		depthLimit = topDepth < VCT_START_DEPTH ? topDepth : VCT_START_DEPTH;
		nullReply = (u16)_nullReply;
		nullHash = _nullReply == NO_CELL ? 0 : zobrist(_attacker ^ 1, _nullReply);
		stackSize = 0;
		depth = 0;
		nodes = 0;
		hash = _attacker ? 0x123456789abcdefull : 0;
		minRow = BOARD_SIZE;
		maxRow = -1;
		plies[0] = 0;
		stackBase[0] = 0;
		firstWin = NO_CELL;
		for (int y = 0; y < BOARD_SIZE; y++)
		{
			if (board.rows[COLOR_X][y] | board.rows[COLOR_O][y])
			{
				if (y < minRow)
					minRow = y;
				maxRow = y;
			}
			for (int c = 0; c < 2; c++)
			{
				u32 stones = board.rows[c][y];
				while (stones)
				{
					hash += zobrist(c, cell(ctz32(stones), y));
					stones &= stones - 1;
				}
			}
		}
	}

	// Adds the two empty cells of a window with three stones of colour c
	HD void add_pair(Pairs &pairs, int d, int x, int y, int c) const
	{
		int e0 = -1;
		int e1 = -1;
		for (int i = 0; i < 5; i++)
		{
			int p = window_cell(d, x, y, i);
			if (!has(board, c, p))
			{
				if (e0 < 0)
					e0 = p;
				else
					e1 = p;
			}
		}
		if (pairs.count >= MAX_PAIRS)
		{
			pairs.overflow = true;
			return;
		}
		pairs.a[pairs.count] = (u16)e0;
		pairs.b[pairs.count++] = (u16)e1;
	}

	// Cells where the owner of the pairs gets two different fives at once. Intersects the answers {cell, e1, e2} of all forks into answers[0..answerCount).
	// returns number of forks; forkCell - one of them
	HD int find_forks(const Pairs &pairs, int *answers, int &answerCount, int &forkCell) const
	{
		int forkCount = 0;
		answerCount = -1;
		for (int s = 0; s < 2 * pairs.count; s++)
		{
			// Different completions of the move; three are enough, then only the cell itself is an answer
			int p = pairs.move(s);
			bool duplicate = false;
			int completions[3];
			int completionCount = 0;
			for (int t = 0; t < 2 * pairs.count; t++)
			{
				if (pairs.move(t) != p)
					continue;
				if (t < s)
				{
					duplicate = true;
					break;
				}
				int completion = pairs.completion(t);
				bool known = false;
				for (int j = 0; j < completionCount; j++)
					known |= completions[j] == completion;
				if (!known && completionCount < 3)
					completions[completionCount++] = completion;
			}
			if (duplicate || completionCount < 2)
				continue;
			forkCell = p;
			forkCount++;

			// Intersect the answers to this fork with the answers to the previous ones
			int c[3] = {p, -1, -1};
			if (completionCount == 2)
			{
				c[1] = completions[0];
				c[2] = completions[1];
			}
			if (answerCount < 0)
			{
				answerCount = 0;
				for (int j = 0; j < 3; j++)
					if (c[j] >= 0)
						answers[answerCount++] = c[j];
			}
			else
			{
				int kept = 0;
				for (int i = 0; i < answerCount; i++)
					if (answers[i] == c[0] || answers[i] == c[1] || answers[i] == c[2])
						answers[kept++] = answers[i];
				answerCount = kept;
			}
		}
		return forkCount;
	}

	HD void push(int p)
	{
		if (stackSize < VCT_STACK_SIZE)
			stack[stackSize++] = (u16)p;
	}

	// Finds fours, threes and, for the attacker, the cells that make two threes at once
	HD void scan_board(BoardScan &scan, int me, bool attacking)
	{
		int opponent = me ^ 1;
		const u32 *own = board.rows[me];
		const u32 *other = board.rows[opponent];
		scan.firstRow = minRow - 4 < 0 ? 0 : minRow - 4;
		scan.lastRow = maxRow > BOARD_SIZE - 5 ? BOARD_SIZE - 5 : maxRow;
		int block = -1; // local copies: the loop is the hottest code of the search
		bool lost = false;
		u32 won = 0;
		scan.own.count = 0;
		scan.other.count = 0;
		scan.own.overflow = false;
		scan.other.overflow = false;
		if (attacking)
			for (int y = scan.firstRow; y <= scan.lastRow + 4; y++)
			{
				oneWindow[y] = 0;
				twoWindows[y] = 0;
			}

		// Sliding window of five rows: m = own stones, t = stones of the opponent
		u32 m0 = own[scan.firstRow];
		u32 m1 = own[scan.firstRow + 1];
		u32 m2 = own[scan.firstRow + 2];
		u32 m3 = own[scan.firstRow + 3];
		u32 t0 = other[scan.firstRow];
		u32 t1 = other[scan.firstRow + 1];
		u32 t2 = other[scan.firstRow + 2];
		u32 t3 = other[scan.firstRow + 3];
		for (int y = scan.firstRow; y <= scan.lastRow; y++)
		{
			u32 m4 = own[y + 4];
			u32 t4 = other[y + 4];
			for (int d = 0; d < 4; d++)
			{
				StoneCounts mine = count_stones(d, m0, m1, m2, m3, m4);
				StoneCounts theirs = count_stones(d, t0, t1, t2, t3, t4);
				u32 theirFour = theirs.four & ~mine.any;
				u32 myThree = mine.three & ~theirs.any;
				u32 theirThree = theirs.three & ~mine.any;
				won |= mine.four & ~theirs.any;

				// Fours of the opponent: two different blocking cells mean a loss
				while (theirFour)
				{
					int x = ctz32(theirFour);
					theirFour &= theirFour - 1;
					for (int i = 0; i < 5; i++)
					{
						int p = window_cell(d, x, y, i);
						if (!has(board, opponent, p))
						{
							if (block >= 0 && block != p)
								lost = true;
							block = p;
						}
					}
				}

				// Threes of both sides
				while (myThree)
				{
					int x = ctz32(myThree);
					myThree &= myThree - 1;
					add_pair(scan.own, d, x, y, me);
				}
				while (theirThree)
				{
					int x = ctz32(theirThree);
					theirThree &= theirThree - 1;
					add_pair(scan.other, d, x, y, opponent);
				}

				// Windows with two own stones and three empty cells: mark their cells
				if (attacking)
				{
					u32 myTwo = mine.two & ~theirs.any & window_starts(d);
					if (myTwo)
						for (int i = 0; i < 5; i++)
						{
							u32 cells = starts_to_cells(d, myTwo, i);
							int row = window_row(d, y, i);
							twoWindows[row] |= oneWindow[row] & cells;
							oneWindow[row] |= cells;
						}
				}
			}
			m0 = m1;
			m1 = m2;
			m2 = m3;
			m3 = m4;
			t0 = t1;
			t1 = t2;
			t2 = t3;
			t3 = t4;
		}
		scan.block = block;
		scan.lost = lost;
		scan.won = won;
	}

	// Attacker to move: wins at once or pushes the moves that make a threat
	HD ScanResult scan_attacker(const BoardScan &scan)
	{
		int answers[3];
		int answerCount;
		int forkCell = -1;

		// Wins that need no search
		if (scan.won)
		{
			plies[depth] = 1;
			return SCAN_WIN;
		}
		if (scan.lost)
			return SCAN_DEAD;
		if (scan.block < 0 && find_forks(scan.own, answers, answerCount, forkCell))
		{
			if (inside(forkCell))
			{
				plies[depth] = 3;
				if (depth == 0)
					firstWin = (u16)forkCell;
				return SCAN_WIN;
			}
		}
		if (depth >= depthLimit)
			return SCAN_FAIL;

		// The four of the defender must be blocked
		if (scan.block >= 0)
		{
			if (!inside(scan.block))
				return SCAN_FAIL;
			push(scan.block);
			return SCAN_CHILDREN;
		}

		// Moves that make two threes at once; a fork of the defender limits them to its answers
		const u32 *own = board.rows[attacker];
		const u32 *other = board.rows[attacker ^ 1];
		bool limited = find_forks(scan.other, answers, answerCount, forkCell) > 0;
		int start = stackSize;
		for (int y = scan.firstRow; y <= scan.lastRow + 4; y++)
		{
			u32 cells = twoWindows[y] & ~(own[y] | other[y]);
			while (cells)
			{
				int p = cell(ctz32(cells), y);
				cells &= cells - 1;
				if (!inside(p))
					continue;
				if (limited)
				{
					bool isAnswer = false;
					for (int i = 0; i < answerCount; i++)
						isAnswer |= answers[i] == p;
					if (!isAnswer)
						continue;
				}
				push(p);
			}
		}

		// Moves that make a four; they go above the quiet ones on the stack, so they are tried first
		int quietEnd = stackSize;
		for (int s = 0; s < 2 * scan.own.count; s++)
		{
			int p = scan.own.move(s);
			if (!inside(p))
				continue;
			bool known = false;
			for (int i = start; i < stackSize; i++)
				if (stack[i] == p)
				{
					if (i < quietEnd)
					{
						stack[i] = stack[quietEnd - 1];
						stack[quietEnd - 1] = (u16)p;
						quietEnd--;
					}
					known = true;
					break;
				}
			if (!known)
				push(p);
		}
		return stackSize > start ? SCAN_CHILDREN : SCAN_FAIL;
	}

	// Defender to move: pushes all the replies that could stop the threat
	HD ScanResult scan_defender(const BoardScan &scan)
	{
		int answers[3];
		int answerCount;
		int forkCell = -1;

		if (scan.won)
			return SCAN_DEAD;
		if (scan.lost)
		{
			plies[depth] = 2;
			return SCAN_WIN;
		}

		// The four of the attacker leaves one reply
		if (scan.block >= 0)
		{
			if (!inside(scan.block))
				return SCAN_FAIL;
			plies[depth] = 2;
			push(scan.block);
			return SCAN_CHILDREN;
		}

		// Without a fork threat of the attacker the defender is free to do anything
		if (scan.own.overflow || scan.other.overflow)
			return SCAN_FAIL;
		if (find_forks(scan.own, answers, answerCount, forkCell))
			return SCAN_DEAD;
		if (!find_forks(scan.other, answers, answerCount, forkCell))
			return SCAN_DEAD;

		// Cells that answer all the forks
		plies[depth] = 4;
		int start = stackSize;
		for (int i = 0; i < answerCount; i++)
		{
			if (!inside(answers[i]))
			{
				stackSize = start;
				return SCAN_FAIL;
			}
			push(answers[i]);
		}

		// Own fours
		for (int s = 0; s < 2 * scan.own.count; s++)
		{
			int p = scan.own.move(s);
			bool known = false;
			for (int i = start; i < stackSize; i++)
				known |= stack[i] == p;
			if (known)
				continue;
			if (!inside(p) || stackSize >= VCT_STACK_SIZE)
			{
				stackSize = start;
				return SCAN_FAIL;
			}
			push(p);
		}
		return stackSize > start ? SCAN_CHILDREN : SCAN_WIN;
	}

	// Scans the node at `depth`. A win sets plies[depth]
	HD ScanResult scan()
	{
		int me = side_to_move(depth);
		bool attacking = me == attacker;
		BoardScan result;
		scan_board(result, me, attacking);
		return attacking ? scan_attacker(result) : scan_defender(result);
	}

	// Table entry: key(40) move(10) plies(7) remaining depth(7)
	static constexpr u64 ENTRY_KEY_MASK = ~0ull << 24;
	static constexpr int ENTRY_MOVE_SHIFT = 14;
	static constexpr int ENTRY_PLIES_SHIFT = 7;
	static constexpr int ENTRY_FIELD_MASK = 127; // of the plies and of the remaining depth
	static constexpr int ANY_DEPTH = 127;		 // remaining depth of a position that fails at any depth

	HD u64 table_key() const { return hash ^ (depth & 1 ? 0x5bd1e995a7c15f39ull : 0); }
	HD static u64 table_slot(u64 key, u64 mask) { return (key * 0x9E3779B97F4A7C15ull >> 20) & mask; }

	// 1 win, 0 fail, -1 unknown; anyDepth: the fail does not depend on the depth limit
	HD int probe(const u64 *table, u64 mask, bool &anyDepth)
	{
		if (!table)
			return -1;
		u64 key = table_key();
		u64 entry = table[table_slot(key, mask)];
		if ((entry ^ key) & ENTRY_KEY_MASK)
			return -1;
		int winPlies = (int)(entry >> ENTRY_PLIES_SHIFT) & ENTRY_FIELD_MASK;
		int remaining = (int)entry & ENTRY_FIELD_MASK;
		if (winPlies)
		{
			plies[depth] = (u8)winPlies;
			return 1;
		}
		anyDepth = remaining == ANY_DEPTH;
		return remaining >= depthLimit - depth + 1 ? 0 : -1;
	}

	HD void store(u64 *table, u64 mask, bool win, bool anyDepth, int move)
	{
		if (!table)
			return;
		u64 key = table_key();
		u64 winPlies = win ? (u64)(plies[depth] & ENTRY_FIELD_MASK) << ENTRY_PLIES_SHIFT : 0;
		u64 remaining = (u64)(anyDepth ? ANY_DEPTH : depthLimit - depth + 1);
		table[table_slot(key, mask)] = (key & ENTRY_KEY_MASK) | (u64)(move & CELL_MASK) << ENTRY_MOVE_SHIFT | winPlies | remaining;
	}

	// Moves the winning move of the same position without nullReply on top of the stack
	HD void apply_hint(const u64 *table, u64 mask)
	{
		if (!table || nullReply == NO_CELL || (depth & 1))
			return;
		u64 key = table_key() - nullHash;
		u64 entry = table[table_slot(key, mask)];
		if (((entry ^ key) & ENTRY_KEY_MASK) || !((entry >> ENTRY_PLIES_SHIFT) & ENTRY_FIELD_MASK))
			return;
		int move = (int)(entry >> ENTRY_MOVE_SHIFT) & CELL_MASK;
		for (int i = stackBase[depth]; i < stackSize; i++)
			if (stack[i] == move)
			{
				stack[i] = stack[stackSize - 1];
				stack[stackSize - 1] = (u16)move;
				return;
			}
	}

	// One step: a scan of one node and the way to the next one. Result for the root or OUT_RUNNING
	HD Outcome step(u64 *table, u64 mask)
	{
		// Scan the current node
		nodes++;
		stackBase[depth] = (u16)stackSize;
		cutoff[depth] = 0;
		ScanResult scanned = scan();
		bool decided = scanned != SCAN_CHILDREN;
		bool win = scanned == SCAN_WIN;
		bool anyDepth = scanned == SCAN_DEAD || (scanned == SCAN_FAIL && depth < depthLimit); // matters for a fail only
		if (decided)
			store(table, mask, win, anyDepth, depth ? 0 : firstWin);
		else
			apply_hint(table, mask);

		for (;;)
		{
			if (decided)
			{
				// Node `depth` is decided, go up
				stackSize = stackBase[depth];
				if (depth == 0)
				{
					if (win)
						return OUT_WIN;
					if (anyDepth || depthLimit >= topDepth)
						return OUT_FAIL;
					depthLimit = depthLimit + VCT_DEPTH_STEP < topDepth ? depthLimit + VCT_DEPTH_STEP : topDepth;
					return OUT_RUNNING; // deepen
				}
				int childPlies = plies[depth];
				depth--;
				int side = side_to_move(depth);
				undo(side, moves[depth]);
				bool attacking = side == attacker;
				if (win)
				{
					if (attacking)
					{
						// One winning move is enough for the attacker
						plies[depth] = (u8)(childPlies + 1);
						if (depth == 0)
							firstWin = moves[0];
						store(table, mask, true, false, moves[depth]);
						continue;
					}
					if (childPlies + 1 > plies[depth])
						plies[depth] = (u8)(childPlies + 1);
				}
				else
				{
					if (!anyDepth)
						cutoff[depth] = 1;
					if (!attacking)
					{
						// One good reply is enough for the defender
						store(table, mask, false, anyDepth, 0);
						continue;
					}
				}
				if (stackSize == stackBase[depth])
				{
					// No moves left: the attacker has failed or the defender has lost
					win = !attacking;
					anyDepth = attacking && !cutoff[depth];
					store(table, mask, win, anyDepth, 0);
					continue;
				}
			}

			// Play the next child
			int side = side_to_move(depth);
			int p = stack[--stackSize];
			moves[depth] = (u16)p;
			play(side, p);
			depth++;
			stackBase[depth] = (u16)stackSize;
			anyDepth = false;
			int known = probe(table, mask, anyDepth);
			if (known < 0)
				return OUT_RUNNING;
			decided = true;
			win = known == 1;
		}
	}
};

// Runs the search until it is finished or has visited `limit` nodes
inline Outcome run_search(Vct &search, u64 *table, u64 mask, u32 limit)
{
	Outcome ok;
	while ((ok = search.step(table, mask)) == OUT_RUNNING)
		if (search.nodes >= limit)
			return OUT_LIMIT;
	return ok;
}

// First winning move of a won search
HD u16 first_win(const Vct &search)
{
	if (search.firstWin == NO_CELL)
		return UNKNOWN_CELL;
	return search.firstWin;
}
