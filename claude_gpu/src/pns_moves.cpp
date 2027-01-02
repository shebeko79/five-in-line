// Static functions on positions: move generation, move values, normal form
#include "pns.h"
#include <chrono>

static constexpr int NO_COORD = 999;

double now()
{
	return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

u64 mix64(u64 z)
{
	z += 0x9E3779B97F4A7C15ull;
	z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
	z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
	return z ^ (z >> 31);
}

Board key_board(const std::vector<Stone> &key)
{
	Box box = bounding_box(key);
	Board b = {};
	for (const Stone &s : key)
		put(b, s.c, cell(s.x + box.shift_x(), s.y + box.shift_y()));
	return b;
}

// Hash that is the same for all shifts, rotations and reflections of a position
u64 Pns::canon(const Stones &stones)
{
	static constexpr int MAX_STONES = 128;
	u64 best = ~0ull;
	for (int t = 0; t < 8; t++)
	{
		// Apply the symmetry and find the corner of the image
		int minX = NO_COORD;
		int minY = NO_COORD;
		int xs[MAX_STONES];
		int ys[MAX_STONES];
		int cs[MAX_STONES];
		int count = 0;
		for (int c = 0; c < 2; c++)
			for (u16 p : stones[c])
			{
				int x = cell_x(p);
				int y = cell_y(p);
				if (t & 1)
					x = -x;
				if (t & 2)
					y = -y;
				if (t & 4)
					std::swap(x, y);
				xs[count] = x;
				ys[count] = y;
				cs[count] = c;
				count++;
				minX = std::min(minX, x);
				minY = std::min(minY, y);
			}

		// The sum does not depend on the order of the stones
		u64 h = 0;
		for (int i = 0; i < count; i++)
			h += mix64((u64)(xs[i] - minX) | (u64)(ys[i] - minY) << 8 | (u64)cs[i] << 16);
		best = std::min(best, mix64(h));
	}
	return best;
}

Board Pns::board(const Stones &stones)
{
	Board b = {};
	for (int c = 0; c < 2; c++)
		for (u16 p : stones[c])
			put(b, c, p);
	return b;
}

// Cells of all windows of five that hold a stone of one colour only - the move set of the original project.
// With distance < ANY_DISTANCE only the cells that close to a stone.
void Pns::legal(const Board &b, std::vector<u16> &out, int distance)
{
	out.clear();

	// Cells of the windows with stones of one colour
	u32 allowed[BOARD_SIZE] = {};
	for (int y = 0; y + 4 < BOARD_SIZE; y++)
		for (int d = 0; d < 4; d++)
		{
			u32 hasStone[2] = {0, 0};
			for (int c = 0; c < 2; c++)
				for (int i = 0; i < 5; i++)
					hasStone[c] |= cells_to_starts(d, b.rows[c], y, i);
			u32 starts = (hasStone[COLOR_X] ^ hasStone[COLOR_O]) & window_starts(d);
			for (int i = 0; i < 5; i++)
				allowed[window_row(d, y, i)] |= starts_to_cells(d, starts, i);
		}
	// horizontal windows of the last rows are never needed: stones stay MARGIN away from the border

	u32 occupied[BOARD_SIZE];
	for (int y = 0; y < BOARD_SIZE; y++)
		occupied[y] = b.rows[COLOR_X][y] | b.rows[COLOR_O][y];

	// Cells close to a stone
	bool limited = distance < ANY_DISTANCE;
	u32 close[BOARD_SIZE] = {};
	if (limited)
		for (int y = 0; y < BOARD_SIZE; y++)
			for (int dy = -distance; dy <= distance; dy++)
				if (y + dy >= 0 && y + dy < BOARD_SIZE)
					for (int dx = 0; dx <= distance; dx++)
						close[y] |= occupied[y + dy] << dx | occupied[y + dy] >> dx;

	// Collect the empty ones
	for (int y = 0; y < BOARD_SIZE; y++)
	{
		u32 cells = allowed[y] & ~occupied[y];
		if (limited)
			cells &= close[y];
		while (cells)
		{
			out.push_back((u16)cell(ctz32(cells), y));
			cells &= cells - 1;
		}
	}
}

// Cells completing a five of colour c
void Pns::fives(const Board &b, int c, std::vector<u16> &out)
{
	out.clear();
	for (int y = 0; y + 4 < BOARD_SIZE; y++)
		for (int d = 0; d < 4; d++)
		{
			u32 own[5];
			u32 other = 0;
			for (int i = 0; i < 5; i++)
			{
				own[i] = cells_to_starts(d, b.rows[c], y, i);
				other |= cells_to_starts(d, b.rows[c ^ 1], y, i);
			}

			// Windows where only the i-th cell is empty
			for (int i = 0; i < 5; i++)
			{
				u32 starts = ~other & ~own[i];
				for (int j = 0; j < 5; j++)
					if (j != i)
						starts &= own[j];
				while (starts)
				{
					int x = ctz32(starts);
					starts &= starts - 1;
					u16 p = (u16)window_cell(d, x, y, i);
					if (std::find(out.begin(), out.end(), p) == out.end())
						out.push_back(p);
				}
			}
		}
}

// Step along a line of direction d
static int step_x(int d)
{
	switch (d)
	{
	case DIR_COLUMN:
		return 0;
	case DIR_ANTIDIAGONAL:
		return -1;
	default:
		return 1;
	}
}
static int step_y(int d)
{
	if (d == DIR_ROW)
		return 0;
	return 1;
}

static bool on_board(int x, int y) { return x >= 0 && y >= 0 && x < BOARD_SIZE && y < BOARD_SIZE; }

// Static value of a quiet move: open windows of five through the cell, own ones count double
int Pns::potential(const Board &b, int p)
{
	static const int WINDOW_VALUE[5] = {0, 2, 7, 20, 60}; // by the number of stones
	int x = cell_x(p);
	int y = cell_y(p);
	int sum = 0;
	for (int d = 0; d < 4; d++)
		for (int k = 0; k < 5; k++)
		{
			int dx = step_x(d);
			int dy = step_y(d);
			int count[2] = {0, 0};
			for (int i = 0; i < 5; i++)
			{
				int wx = x + (i - k) * dx;
				int wy = y + (i - k) * dy;
				if (!on_board(wx, wy))
				{
					// counts for nobody
					count[COLOR_X] = 1;
					count[COLOR_O] = 1;
					break;
				}
				int q = cell(wx, wy);
				count[COLOR_X] += has(b, COLOR_X, q);
				count[COLOR_O] += has(b, COLOR_O, q);
			}
			if (!count[COLOR_O])
				sum += 2 * WINDOW_VALUE[count[COLOR_X]];
			else if (!count[COLOR_X])
				sum += WINDOW_VALUE[count[COLOR_O]];
		}
	return sum;
}

// Index of the weight for the line of direction d through the cell: pattern of four cells each way (see tools/rank.cpp)
int Pns::feature(const Board &b, int p, int d)
{
	static constexpr int REACH = 4;
	int x = cell_x(p);
	int y = cell_y(p);

	// Contents of the cells: 0 = empty or outside, 1 = X, 2 = O
	int contents[2 * REACH];
	int count = 0;
	for (int i = -REACH; i <= REACH; i++)
	{
		if (i == 0)
			continue;
		int lx = x + i * step_x(d);
		int ly = y + i * step_y(d);
		int v = 0;
		if (on_board(lx, ly))
		{
			if (has(b, COLOR_X, cell(lx, ly)))
				v = 1;
			else if (has(b, COLOR_O, cell(lx, ly)))
				v = 2;
		}
		contents[count++] = v;
	}

	// The pattern read from both ends, the smaller number counts
	int forward = 0;
	int backward = 0;
	for (int i = 0; i < 2 * REACH; i++)
	{
		forward = forward * 3 + contents[i];
		backward = backward * 3 + contents[2 * REACH - 1 - i];
	}
	int diagonal = d >= DIR_DIAGONAL;
	return (std::min(forward, backward) << 1) | diagonal;
}

// Learned value of a quiet move: weights of the four line patterns through the cell
double Pns::learned_value(const Board &b, int p) const
{
	double sum = 0;
	for (int d = 0; d < 4; d++)
		sum += params.weights[feature(b, p, d)];
	return sum;
}
