#include "dump.h"
#include <algorithm>
#include <cstring>

// Bytes per item in the parts of a dump line
static constexpr int KEY_ITEM = 3;	  // x, y, colour
static constexpr int TREE_ITEM = 6;	  // x, y, value (4 bytes)
static constexpr int SOLVED_ITEM = 3; // x, y, plies

void Box::add(int x, int y)
{
	minX = std::min(minX, x);
	maxX = std::max(maxX, x);
	minY = std::min(minY, y);
	maxY = std::max(maxY, y);
}

Box bounding_box(const std::vector<Stone> &key)
{
	Box box;
	for (const Stone &s : key)
		box.add(s.x, s.y);
	return box;
}

static int hex_digit(char c)
{
	if (c <= '9')
		return c - '0';
	return (c | 32) - 'a' + 10;
}

std::vector<unsigned char> unhex(const std::string &s)
{
	std::vector<unsigned char> bytes(s.size() / 2);
	for (size_t i = 0; i < bytes.size(); i++)
		bytes[i] = hex_digit(s[2 * i]) * 16 + hex_digit(s[2 * i + 1]);
	return bytes;
}

std::vector<Stone> parse_key(const std::string &s)
{
	std::vector<unsigned char> bytes = unhex(s);
	std::vector<Stone> key;
	for (size_t i = 0; i + KEY_ITEM <= bytes.size(); i += KEY_ITEM)
		key.push_back({(signed char)bytes[i], (signed char)bytes[i + 1], bytes[i + 2] - 1});
	return key;
}

static std::vector<ScoredMove> parse_solved(const std::string &s)
{
	std::vector<unsigned char> bytes = unhex(s);
	std::vector<ScoredMove> moves;
	for (size_t i = 0; i + SOLVED_ITEM <= bytes.size(); i += SOLVED_ITEM)
		moves.push_back({(signed char)bytes[i], (signed char)bytes[i + 1], bytes[i + 2]});
	return moves;
}

static std::vector<ScoredMove> parse_tree(const std::string &s)
{
	std::vector<unsigned char> bytes = unhex(s);
	std::vector<ScoredMove> moves;
	for (size_t i = 0; i + TREE_ITEM <= bytes.size(); i += TREE_ITEM)
	{
		int value;
		memcpy(&value, &bytes[i + 2], sizeof(value));
		moves.push_back({(signed char)bytes[i], (signed char)bytes[i + 1], value});
	}
	return moves;
}

// key;tree;wins;fails
Record parse_record(std::string s)
{
	while (!s.empty() && (s.back() == '\r' || s.back() == '\n'))
		s.pop_back();

	std::string parts[4];
	size_t start = 0;
	for (int i = 0; i < 4 && start <= s.size(); i++)
	{
		size_t end = s.find(';', start);
		if (end == std::string::npos)
			end = s.size();
		parts[i] = s.substr(start, end - start);
		start = end + 1;
	}

	Record r;
	r.key = parse_key(parts[0]);
	r.tree = parse_tree(parts[1]);
	r.wins = parse_solved(parts[2]);
	r.fails = parse_solved(parts[3]);
	return r;
}
