// Writes the X-win proof found by Pns as a dump in the format of f5_complete.txt
#pragma once
#include "pns.h"
#include <map>
#include <string>
#include <unordered_set>

constexpr char TREE_WIN_HEX[] = "e8030000"; // TREE_WIN as four bytes

// Symmetry and shift that turn a position into its normal form
struct Symmetry
{
	int type = 0; // bit 0: mirror x, bit 1: mirror y, bit 2: swap x and y
	int shiftX = 0;
	int shiftY = 0;

	void map(int p, int &x, int &y) const;
	void rotate(int &x, int &y) const; // without the shift
};

Symmetry normal_form(const Stones &stones);
std::string key_text(const Stones &stones, const Symmetry &symmetry);
void append_hex(std::string &s, int byte);

struct Emit
{
	// Result of the search that refutes a reply
	struct Refutation
	{
		Outcome ok = OUT_FAIL;
		int plies = 0;
		u32 nodes = 0;
		u16 win = NO_CELL;
	};

	Pns &pns;
	std::map<int, std::vector<std::string>> lines; // by the number of stones
	std::unordered_set<u64> done;				   // positions that have been written
	std::vector<u64> table;
	std::vector<u64> smallTable;

	// Statistics
	size_t states = 0;
	size_t solved = 0; // replies left to the checker as leaves
	size_t problems = 0;
	size_t split = 0; // long leaves written out move by move
	size_t reused = 0;

	Emit(Pns &_pns);

	static Refutation prove(const Board &b, std::vector<u64> &table);
	void write_x_line(const Stones &stones, int win);
	void write_x_node(u32 id);
	void write_o_state(const Stones &from, const And *a, int move);

	void write(const char *file);
	void run(u32 root, const char *file);
	void partial(int maxStones, const char *file);
};
