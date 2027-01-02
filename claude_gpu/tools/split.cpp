// split <in> <out>   rewrites the long leaves of a dump (17 plies and more) as explicit states, so that the checker can follow them
#include "../src/emit.h"

static constexpr int LONG_VALUE = 18; // plies + 1, as written in the dump

struct Line
{
	std::string text;
	Record record;
};

// Position of a dump line on the board; x and y of the dump start at zero
struct Position
{
	Stones stones;
	int shiftX;
	int shiftY;

	Position(const std::vector<Stone> &key)
	{
		int maxX = 0;
		int maxY = 0;
		for (const Stone &s : key)
		{
			maxX = std::max(maxX, s.x);
			maxY = std::max(maxY, s.y);
		}
		shiftX = 16 - (maxX + 1) / 2;
		shiftY = 16 - (maxY + 1) / 2;
		for (const Stone &s : key)
			stones[s.c].push_back((u16)cell(s.x + shiftX, s.y + shiftY));
	}
};

struct HardReply
{
	u16 move;
	u16 win;
};

static std::vector<Line> load(const char *file)
{
	std::ifstream f(file);
	std::vector<Line> lines;
	std::string text;
	while (std::getline(f, text))
	{
		while (!text.empty() && text.back() == '\r')
			text.pop_back();
		lines.push_back({text, parse_record(text)});
	}
	return lines;
}

// Moves the long leaves of a line to its tree part and writes the states they refer to. Returns the number of moved leaves
static size_t split_line(Emit &emit, const Line &line)
{
	const Record &r = line.record;
	Position position(r.key);
	size_t keyEnd = line.text.find(';');
	size_t treeEnd = line.text.find(';', keyEnd + 1);
	std::string key = line.text.substr(0, keyEnd);
	std::string treePart = line.text.substr(keyEnd + 1, treeEnd - keyEnd - 1);
	std::string solvedPart;
	std::vector<HardReply> hardReplies;
	for (const ScoredMove &m : r.fails)
	{
		u16 move = (u16)cell(m.x + position.shiftX, m.y + position.shiftY);
		u16 win = NO_CELL;
		if (m.value >= LONG_VALUE)
		{
			Board b = Pns::board(position.stones);
			put(b, COLOR_O, move);
			std::fill(emit.table.begin(), emit.table.end(), 0);
			Emit::Refutation refutation = Emit::prove(b, emit.table);
			if (refutation.ok == OUT_WIN)
				win = refutation.win;
			else
				emit.problems++;
		}
		std::string &part = win != NO_CELL ? treePart : solvedPart;
		append_hex(part, m.x);
		append_hex(part, m.y);
		if (win != NO_CELL)
		{
			part += TREE_WIN_HEX;
			hardReplies.push_back({move, win});
		}
		else
			append_hex(part, m.value);
	}
	emit.lines[(int)r.key.size()].push_back(key + ";" + treePart + ";;" + solvedPart);

	for (const HardReply &h : hardReplies)
	{
		Stones next = {position.stones[COLOR_X], position.stones[COLOR_O]};
		next[COLOR_O].push_back(h.move);
		if (!emit.done.insert(Pns::canon(next)).second)
			continue;
		emit.write_x_line(next, h.win);
		emit.write_o_state(next, nullptr, h.win);
	}
	return hardReplies.size();
}

int main(int argc, char **argv)
{
	// Emit needs a search object, but the card is never used: the memory stands in for it
	alignas(64) static char gpuMemory[sizeof(Gpu)];
	Pns pns(*reinterpret_cast<Gpu *>(gpuMemory));
	Emit emit(pns);
	std::vector<Line> lines = load(argv[1]);
	for (const Line &line : lines)
		emit.done.insert(Pns::canon(Position(line.record.key).stones));

	size_t moved = 0;
	for (const Line &line : lines)
	{
		bool hasLong = false;
		for (const ScoredMove &m : line.record.fails)
			hasLong |= m.value >= LONG_VALUE;
		if (hasLong)
			moved += split_line(emit, line);
		else
			emit.lines[(int)line.record.key.size()].push_back(line.text);
	}
	printf("moved %zu leaves\n", moved);
	emit.write(argv[2]);
}
