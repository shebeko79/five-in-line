// Helpers shared by the tools that read dumps
#pragma once
#include "../src/pns.h"

// Normal form of a dump key, the same for all the symmetric images
inline u64 canon_key(const std::vector<Stone> &key)
{
	static constexpr int SHIFT = 16; // dump coordinates start at zero or are slightly negative
	Stones stones;
	for (const Stone &s : key)
		stones[s.c].push_back((u16)cell(s.x + SHIFT, s.y + SHIFT));
	return Pns::canon(stones);
}

inline bool x_to_move(const std::vector<Stone> &key) { return key.size() % 2 == 0; }

// Key of the position after a move of the side to move
inline std::vector<Stone> child_key(const std::vector<Stone> &key, const ScoredMove &move)
{
	std::vector<Stone> child = key;
	child.push_back({move.x, move.y, x_to_move(key) ? COLOR_X : COLOR_O});
	return child;
}

// Key of the first move of X, the root of the whole proof
inline std::vector<Stone> first_move_key() { return {{0, 0, COLOR_X}}; }
