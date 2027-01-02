// Reading of dump lines / keys in the original project format.
#pragma once
#include <string>
#include <vector>
#include <fstream>

constexpr int TREE_WIN = 1000; // value of a tree move that wins for X

struct Stone
{
	int x;
	int y;
	int c; // 0 = X, 1 = O
};

struct ScoredMove
{
	int x;
	int y;
	int value;
};

// One line of a dump: a position, the moves that lead to other lines and the moves decided by a search alone
struct Record
{
	std::vector<Stone> key;
	std::vector<ScoredMove> tree;
	std::vector<ScoredMove> wins;  // value = plies
	std::vector<ScoredMove> fails; // value = plies
};

// Bounding box of stones
struct Box
{
	int minX = 99;
	int maxX = -99;
	int minY = 99;
	int maxY = -99;

	void add(int x, int y);

	// shift that moves the middle of the box to the middle of the board window
	int shift_x() const { return 16 - (minX + maxX + 1) / 2; }
	int shift_y() const { return 16 - (minY + maxY + 1) / 2; }
};

Box bounding_box(const std::vector<Stone> &key);
std::vector<unsigned char> unhex(const std::string &s);
std::vector<Stone> parse_key(const std::string &s);
Record parse_record(std::string s);
