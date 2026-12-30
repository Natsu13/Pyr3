#pragma once
#include "Bytecode.h"

//Where are variables for debugger while the code is optimized. Every instruction has notes about variables which have new value: before it (it's true
//for everybody who comes there) and behind it (only for who continues to the next one). Notes aren't use of the register, so the code is the same without them
class VariableNotes {
private:
	vector<VariableNote> list;
	vector<bool> is_noted;		//registers
public:
	void clear() { list.clear(); is_noted.clear(); }
	VariableNote& operator[](int index) { return list[index]; }
	int count() const { return (int)list.size(); }

	int add(VariableNote note) {
		note.next = -1;
		if (note.kind == NOTE_REGISTER) use(note.reg);
		list.push_back(note);
		return count() - 1;
	}
	void use(int reg) {
		if (reg >= (int)is_noted.size()) is_noted.resize(reg + 1, false);
		is_noted[reg] = true;
	}
	bool has(int reg) const { return reg >= 0 && reg < (int)is_noted.size() && is_noted[reg]; }

	//Rows of notes, -1 is empty one. The second one is joined to the end of the first one
	int join(int first, int second) {
		if (first < 0) return second;
		int last = first;
		while (list[last].next >= 0) last = list[last].next;
		list[last].next = second;
		return first;
	}
	void lose(int first) { for (int i = first; i >= 0; i = list[i].next) list[i].kind = NOTE_LOST; }
	//These notes will be skipped by a new jump, nobody knows there which value is right
	int join_lost(int skipped, int first) {
		for (int i = skipped; i >= 0; i = list[i].next) {
			bool is_known = false;
			for (int q = first; q >= 0; q = list[q].next)
				is_known |= list[q].variable == list[i].variable && list[q].offset == list[i].offset && list[q].size == list[i].size;
			if (is_known) continue;
			VariableNote lost = list[i];
			lost.kind = NOTE_LOST;
			first = join(add(lost), first);
		}
		return first;
	}
	void replace(int first, int reg, const VariableNote& by) {
		for (int i = first; i >= 0; i = list[i].next) {
			auto& it = list[i];
			if (it.kind != NOTE_REGISTER || it.reg != reg) continue;
			it.kind = by.kind;
			it.reg = by.reg;
			it.number = by.number;
			if (by.kind == NOTE_REGISTER) use(by.reg);
		}
	}

	//The instruction doesn't write the register any more, so all notes which it reaches have the value elsewhere.
	//visit_results(instruction, visit) goes through changed registers, continues(block) is true when it runs only after the previous block
	template<class Code, class Blocks, class Visit, class Continues>
	void move(Code& code, Blocks& blocks, int block, int place, int reg, VariableNote by, Visit visit_results, Continues continues) {
		if (!has(reg)) return;
		vector<bool> visited(blocks.size(), false);
		vector<pair<int, VariableNote>> waiting;
		//Returns false when there is other value from some place
		auto scan = [&](int from, int to, VariableNote& by) {
			for (int i = from; i < to; i++) {
				if (i != place) {
					replace(code[i].before, reg, by);
					if (!code[i].removed) {
						bool is_end = false, is_overwritten = false;
						visit_results(code[i], [&](int& result) {
							is_end |= result == reg;
							is_overwritten |= by.kind == NOTE_REGISTER && result == by.reg;
						});
						if (is_end) return false;
						if (is_overwritten) by.kind = NOTE_LOST;
					}
				}
				replace(code[i].behind, reg, by);
			}
			return true;
		};
		auto leave = [&](int block, const VariableNote& by) {
			for (int next : blocks[block].next) {
				if (visited[next]) continue;
				visited[next] = true;
				waiting.push_back({ next, by });
				if (next != block + 1 || !continues(next)) waiting.back().second.kind = NOTE_LOST;
			}
		};
		if (scan(place, blocks[block].end, by)) leave(block, by);
		while (!waiting.empty()) {
			auto it = waiting.back();
			waiting.pop_back();
			bool is_first = it.first == block;
			if (is_first) {
				if (scan(blocks[block].start, place, it.second)) replace(code[place].before, reg, it.second);
			}
			else if (scan(blocks[it.first].start, blocks[it.first].end, it.second)) leave(it.first, it.second);
		}
	}
};
