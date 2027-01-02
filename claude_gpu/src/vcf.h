// Board helpers and VCF (victory by continuous fours) search on bitboards. Shared by CPU and GPU.
// Board is a 32x32 window. Cells closer than MARGIN to the border are never used by the
// attacker or as forced replies, so nothing can happen outside of the window unnoticed.
#pragma once
#include <cstdint>
#ifdef _MSC_VER
#include <intrin.h>
#endif
#ifdef __CUDACC__
#define HD __host__ __device__ __forceinline__
#elif defined(_MSC_VER)
#define HD __forceinline // a few percent faster than plain inline
#else
#define HD inline
#endif
typedef uint32_t u32;
typedef uint64_t u64;
typedef uint16_t u16;
typedef uint8_t u8;

constexpr int BOARD_SIZE = 32;
constexpr int MARGIN = 5;
constexpr int CELL_COUNT = BOARD_SIZE * BOARD_SIZE;
constexpr int CELL_MASK = CELL_COUNT - 1;
constexpr int CELL_BITS = 10;

constexpr int COLOR_X = 0;
constexpr int COLOR_O = 1;

constexpr u16 NO_CELL = 0xffff;
constexpr u16 UNKNOWN_CELL = 0xfffe; // X wins, but the search did not record the first move
constexpr u32 NO_HINT = 0xffffffffu;
constexpr u32 HASH_MULTIPLIER = 0x9E3779B1u;

// Limits of the VCF search
constexpr int VCF_MAX_DEPTH = 24;
constexpr int VCF_STACK_SIZE = 224;
constexpr int VCF_VISITED_SIZE = 256;
constexpr int VCF_HINT_LENGTH = 16;

// Direction of a window of five cells
enum Direction
{
	DIR_ROW,		  // (+1, 0)
	DIR_COLUMN,		  // (0, +1)
	DIR_DIAGONAL,	  // (+1, +1)
	DIR_ANTIDIAGONAL, // (-1, +1)
};

// Result of a threat search
enum Outcome : int8_t
{
	OUT_RUNNING = -1, // the search is not finished yet
	OUT_FAIL = 0,	  // no win by threats
	OUT_WIN = 1,
	OUT_LIMIT = 2, // the node limit was hit
};

struct Board
{
	u32 rows[2][BOARD_SIZE]; // rows[color][y], bit x
};

HD int cell(int x, int y) { return y * BOARD_SIZE + x; }
HD int cell_x(int p) { return p & (BOARD_SIZE - 1); }
HD int cell_y(int p) { return p >> 5; }
HD void put(Board &b, int c, int p) { b.rows[c][cell_y(p)] |= 1u << cell_x(p); }
HD void del(Board &b, int c, int p) { b.rows[c][cell_y(p)] &= ~(1u << cell_x(p)); }
HD bool has(const Board &b, int c, int p) { return (b.rows[c][cell_y(p)] >> cell_x(p)) & 1; }

HD int ctz32(u32 v)
{
#ifdef __CUDA_ARCH__
	return __ffs(v) - 1;
#elif defined(_MSC_VER)
	unsigned long i;
	_BitScanForward(&i, v);
	return (int)i;
#else
	return __builtin_ctz(v);
#endif
}

// Bitwise majority: the carry of a + b + c
HD u32 majority(u32 a, u32 b, u32 c) { return (a & b) | (c & (a | b)); }

HD u32 mix(u32 h)
{
	h ^= h >> 16;
	h *= 0x85ebca6bu;
	h ^= h >> 13;
	h *= 0xc2b2ae35u;
	h ^= h >> 16;
	return h;
}

HD bool inside(int p)
{
	int x = cell_x(p);
	int y = cell_y(p);
	return x >= MARGIN && x < BOARD_SIZE - MARGIN && y >= MARGIN && y < BOARD_SIZE - MARGIN;
}

// i-th cell of the window of direction d starting at (x,y)
HD int window_cell(int d, int x, int y, int i)
{
	switch (d)
	{
	case DIR_ROW:
		return cell(x + i, y);
	case DIR_COLUMN:
		return cell(x, y + i);
	case DIR_DIAGONAL:
		return cell(x + i, y + i);
	default:
		return cell(x - i, y + i);
	}
}

// Cells 1..4 of all the windows of one direction that start in the same row: bit x belongs to the window starting at x.
// r0..r4: the row where the windows start (it is cell 0) and the four rows below it
// The results are references: with a returned struct MSVC made the whole search twice slower.
HD void window_bits(int d, u32 r0, u32 r1, u32 r2, u32 r3, u32 r4, u32 &c1, u32 &c2, u32 &c3, u32 &c4)
{
	switch (d)
	{
	case DIR_ROW:
		c1 = r0 >> 1;
		c2 = r0 >> 2;
		c3 = r0 >> 3;
		c4 = r0 >> 4;
		break;
	case DIR_COLUMN:
		c1 = r1;
		c2 = r2;
		c3 = r3;
		c4 = r4;
		break;
	case DIR_DIAGONAL:
		c1 = r1 >> 1;
		c2 = r2 >> 2;
		c3 = r3 >> 3;
		c4 = r4 >> 4;
		break;
	default:
		c1 = r1 << 1;
		c2 = r2 << 2;
		c3 = r3 << 3;
		c4 = r4 << 4;
		break;
	}
}

// How many stones of one colour the windows of one direction hold: bit x belongs to the window starting at x
struct StoneCounts
{
	u32 any;
	u32 two;
	u32 three;
	u32 four;
};

// Bit-parallel adder: count = low + 2 * (carry1 + carry2). Five stones are not reported separately.
HD StoneCounts count_stones(int d, u32 r0, u32 r1, u32 r2, u32 r3, u32 r4)
{
	u32 c0 = r0;
	u32 c1;
	u32 c2;
	u32 c3;
	u32 c4;
	window_bits(d, r0, r1, r2, r3, r4, c1, c2, c3, c4);
	u32 sum = c0 ^ c1 ^ c2;
	u32 carry1 = majority(c0, c1, c2);
	u32 low = sum ^ c3 ^ c4;
	u32 carry2 = majority(sum, c3, c4);
	StoneCounts n;
	n.any = c0 | c1 | c2 | c3 | c4;
	n.two = ~low & (carry1 ^ carry2);
	n.three = low & (carry1 ^ carry2);
	n.four = ~low & carry1 & carry2;
	return n;
}

// Columns where a window of direction d can start without leaving the board sideways
HD u32 window_starts(int d)
{
	switch (d)
	{
	case DIR_ROW:
	case DIR_DIAGONAL:
		return 0x0fffffffu;
	case DIR_COLUMN:
		return 0xffffffffu;
	default:
		return 0xfffffff0u;
	}
}

// Row of the i-th cell of a window that starts in row y
HD int window_row(int d, int y, int i) { return d == DIR_ROW ? y : y + i; }

// Turns a mask of window starts into the mask of their i-th cells (in row window_row(d, y, i))
HD u32 starts_to_cells(int d, u32 starts, int i)
{
	switch (d)
	{
	case DIR_ROW:
	case DIR_DIAGONAL:
		return starts << i;
	case DIR_COLUMN:
		return starts;
	default:
		return starts >> i;
	}
}

// The opposite: stones on the i-th cells of the windows starting in row y, moved to the window starts
HD u32 cells_to_starts(int d, const u32 *rows, int y, int i)
{
	u32 cells = rows[window_row(d, y, i)];
	switch (d)
	{
	case DIR_ROW:
	case DIR_DIAGONAL:
		return cells >> i;
	case DIR_COLUMN:
		return cells;
	default:
		return cells << i;
	}
}

// One search of a batch: position `pos` with up to two extra stones, `side` attacks and is to move
struct VcfQuery
{
	u32 pos;
	u16 s1; // extra stones, NO_CELL = none
	u16 s2;
	u8 c1; // their colours
	u8 c2;
	u8 side;
	u8 pad;
	u32 hint; // see Vct::init, NO_HINT = none
};
struct VcfResult
{
	u16 first; // first winning move
	u8 plies;  // plies till the five
	Outcome ok;
	u32 nodes;
};

struct Vcf
{
	static constexpr int DEPTH_SHIFT = 2 * CELL_BITS;
	static constexpr u32 MOVE_PAIR_MASK = (1u << DEPTH_SHIFT) - 1;

	Board board;
	u32 stack[VCF_STACK_SIZE];
	u16 attackerMoves[VCF_MAX_DEPTH];
	u16 defenderMoves[VCF_MAX_DEPTH];
	int stackSize;
	int depth;
	int side;
	int minRow; // rows that hold stones
	int maxRow;
	u32 nodes;
	u32 hash;
	u32 tag;
	bool onHint; // the line played so far follows the hint

	// stack entry: move of the attacker, forced reply, depth
	HD static u32 pack(int move, int reply, int depth)
	{
		return (u32)move | (u32)reply << CELL_BITS | (u32)depth << DEPTH_SHIFT;
	}

	HD static u32 zobrist(int c, int p) { return mix((u32)(c * CELL_COUNT + p + 1) * HASH_MULTIPLIER); }

	HD void init(int _side, u32 _tag)
	{
		side = _side;
		stackSize = 0;
		depth = 0;
		nodes = 0;
		hash = 0;
		tag = _tag * HASH_MULTIPLIER;
		onHint = true;
		minRow = BOARD_SIZE;
		maxRow = -1;
		for (int y = 0; y < BOARD_SIZE; y++)
			if (board.rows[COLOR_X][y] | board.rows[COLOR_O][y])
			{
				if (y < minRow)
					minRow = y;
				maxRow = y;
			}
	}

	// Examines the position with `side` to move. 1: wins now, 0: candidates (if any) are pushed.
	HD int expand(const u32 *hint, int stride)
	{
		const u32 *own = board.rows[side];
		const u32 *other = board.rows[side ^ 1];
		int firstRow = minRow - 4 < 0 ? 0 : minRow - 4;
		int lastRow = maxRow > BOARD_SIZE - 5 ? BOARD_SIZE - 5 : maxRow;
		int block = -1; // the cell that stops the four of the opponent
		bool lost = false;
		int start = stackSize;
		u32 won = 0;

		// Sliding window of five rows: m = own stones, t = stones of the opponent
		u32 m0 = own[firstRow];
		u32 m1 = own[firstRow + 1];
		u32 m2 = own[firstRow + 2];
		u32 m3 = own[firstRow + 3];
		u32 t0 = other[firstRow];
		u32 t1 = other[firstRow + 1];
		u32 t2 = other[firstRow + 2];
		u32 t3 = other[firstRow + 3];
		for (int y = firstRow; y <= lastRow; y++)
		{
			u32 m4 = own[y + 4];
			u32 t4 = other[y + 4];
			if (m0 | m1 | m2 | m3 | m4 | t0 | t1 | t2 | t3 | t4)
				for (int d = 0; d < 4; d++)
				{
					StoneCounts mine = count_stones(d, m0, m1, m2, m3, m4);
					StoneCounts theirs = count_stones(d, t0, t1, t2, t3, t4);
					u32 three = mine.three & ~theirs.any;
					u32 theirFour = theirs.four & ~mine.any;
					won |= mine.four & ~theirs.any;

					// Fours of the opponent: two different blocking cells mean a loss
					while (theirFour)
					{
						int x = ctz32(theirFour);
						theirFour &= theirFour - 1;
						for (int i = 0; i < 5; i++)
						{
							int p = window_cell(d, x, y, i);
							if (!has(board, side ^ 1, p))
							{
								if (block >= 0 && block != p)
									lost = true;
								block = p;
							}
						}
					}

					// Own threes: either empty cell makes a four, the other one is the forced reply
					while (three)
					{
						int x = ctz32(three);
						three &= three - 1;
						int e0 = -1;
						int e1 = -1;
						for (int i = 0; i < 5; i++)
						{
							int p = window_cell(d, x, y, i);
							if (!has(board, side, p))
							{
								if (e0 < 0)
									e0 = p;
								else
									e1 = p;
							}
						}
						if (inside(e0) && inside(e1) && stackSize + 2 <= VCF_STACK_SIZE)
						{
							stack[stackSize++] = pack(e0, e1, depth);
							stack[stackSize++] = pack(e1, e0, depth);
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
		if (won)
			return 1;
		if (lost || depth >= VCF_MAX_DEPTH)
		{
			stackSize = start;
			return 0;
		}

		// The opponent has a four: only the fours that block it are left
		if (block >= 0)
		{
			int kept = start;
			for (int i = start; i < stackSize; i++)
				if ((int)(stack[i] & CELL_MASK) == block)
					stack[kept++] = stack[i];
			stackSize = kept;
		}

		// Move the hinted pair to the top of the stack
		if (hint && onHint && depth < VCF_HINT_LENGTH)
		{
			u32 h = hint[depth * stride];
			if (h != NO_HINT)
				for (int i = start; i < stackSize; i++)
					if ((stack[i] & MOVE_PAIR_MASK) == h)
					{
						stack[i] = stack[stackSize - 1];
						stack[stackSize - 1] = pack(h & CELL_MASK, h >> CELL_BITS, depth);
						break;
					}
		}
		return 0;
	}

	HD void include_row(int y)
	{
		if (y < minRow)
			minRow = y;
		if (y > maxRow)
			maxRow = y;
	}

	// Pops next move pair and plays it. false: nothing left
	HD bool next(u32 *visited, const u32 *hint, int stride)
	{
		while (stackSize > 0)
		{
			u32 entry = stack[--stackSize];
			int move = entry & CELL_MASK;
			int reply = (entry >> CELL_BITS) & CELL_MASK;
			int entryDepth = entry >> DEPTH_SHIFT;

			// Take back the moves below the depth of the entry
			while (depth > entryDepth)
			{
				--depth;
				del(board, side, attackerMoves[depth]);
				del(board, side ^ 1, defenderMoves[depth]);
				hash -= zobrist(0, attackerMoves[depth]) + zobrist(1, defenderMoves[depth]);
				onHint = false;
			}

			// Skip the positions that have been visited already
			u32 newHash = hash + zobrist(0, move) + zobrist(1, reply);
			u32 key = newHash ^ tag;
			u32 slot = mix(key) % VCF_VISITED_SIZE;
			if (visited[slot] == key)
				continue;
			visited[slot] = key;

			if (onHint)
				onHint = hint && entryDepth < VCF_HINT_LENGTH && hint[entryDepth * stride] == (entry & MOVE_PAIR_MASK);
			attackerMoves[depth] = (u16)move;
			defenderMoves[depth] = (u16)reply;
			++depth;
			hash = newHash;
			put(board, side, move);
			put(board, side ^ 1, reply);
			include_row(cell_y(move));
			include_row(cell_y(reply));
			return true;
		}
		return false;
	}

	// first move of the winning line
	HD int first_move() const
	{
		if (depth > 0)
			return attackerMoves[0];
		return five_cell(side);
	}

	// a cell that completes a five of colour c
	HD int five_cell(int c) const
	{
		for (int y = 0; y < BOARD_SIZE - 4; y++)
			for (int d = 0; d < 4; d++)
				for (int x = 0; x < BOARD_SIZE; x++)
				{
					if (!((window_starts(d) >> x) & 1))
						continue;
					int stones = 0;
					int empty = -1;
					for (int i = 0; i < 5; i++)
					{
						int p = window_cell(d, x, y, i);
						if (has(board, c, p))
							stones++;
						else if (!has(board, c ^ 1, p))
							empty = p;
					}
					if (stones == 4 && empty >= 0)
						return empty;
				}
		return NO_CELL;
	}
};
