#include "NativeCode.h"
#include <functional>

typedef function<void(int&)> Visitor;

static void visit_uses(NativeInstruction& it, const Visitor& visit) {
	if (it.removed) return;
	if (it.typed >= 0) {
		bool is_store = it.typed == TYPED_STORE;
		if (is_store) visit(it.r);
		if (!(is_store && it.constant)) visit(it.a);
		if (it.typed <= TYPED_LE && !it.constant) visit(it.b);
		return;
	}
	switch (it.instruction) {
	case OP_MOVE: case OP_U64_TO_F32: case OP_U64_TO_F64: case OP_NOT:	visit(it.a); break;
	case OP_JUMP_IF: case OP_JUMP_IF_NOT:							if (!it.fused) visit(it.a); break;
	case OP_ZERO:													visit(it.r); break;
	case OP_COPY:													visit(it.r); visit(it.a); break;
	case OP_OFFSET: case OP_CHECK_INDEX:
		visit(it.a);
		if (!it.constant) visit(it.b);
		break;
	case OP_CALL: case OP_CALL_FOREIGN: case OP_CALL_VALUE: case OP_ASM: case OP_RETURN:
		for (int& reg : it.arguments) visit(reg);
		break;
	}
}

static void visit_results(NativeInstruction& it, const Visitor& visit) {
	if (it.removed || it.fused) return;
	if (it.typed >= 0) {
		if (it.typed != TYPED_STORE) visit(it.r);
		return;
	}
	switch (it.instruction) {
	case OP_CONST: case OP_MOVE: case OP_U64_TO_F32: case OP_U64_TO_F64: case OP_NOT: case OP_LOCAL_ADDRESS: case OP_GLOBAL_ADDRESS:
	case OP_OFFSET: case OP_CALL_FOREIGN: case OP_CALLBACK: case OP_NATIVE:
		visit(it.r);
		break;
	case OP_CALL: case OP_CALL_VALUE: case OP_ASM:
		for (int& reg : it.results) visit(reg);
		break;
	}
}

//x + 0, x * 1
static bool is_without_change(const NativeInstruction& it) {
	if (!it.constant) return false;
	switch (it.typed) {
	case TYPED_ADD: case TYPED_SUB: case TYPED_BIT_OR: case TYPED_BIT_XOR: case TYPED_SHIFT_LEFT: case TYPED_SHIFT_RIGHT:	return it.value == 0;
	case TYPED_MUL: case TYPED_DIV:																		return it.value == 1;
	}
	return false;
}

static bool is_comparison(const NativeInstruction& it) { return it.typed >= TYPED_EQ && it.typed <= TYPED_LE; }
static bool is_jump(const NativeInstruction& it) {
	return it.typed < 0 && (it.instruction == OP_JUMP || it.instruction == OP_JUMP_IF || it.instruction == OP_JUMP_IF_NOT);
}

//Without result it does nothing
static bool is_pure(const NativeInstruction& it) {
	if (it.typed >= 0) {
		if (it.typed == TYPED_DIV || it.typed == TYPED_MOD) return it.constant || is_float_kind(it.kind);
		return it.typed != TYPED_STORE && it.typed != TYPED_LOAD; //address can be wrong
	}
	switch (it.instruction) {
	case OP_CONST: case OP_MOVE: case OP_U64_TO_F32: case OP_U64_TO_F64: case OP_NOT: case OP_LOCAL_ADDRESS: case OP_GLOBAL_ADDRESS:
	case OP_OFFSET: case OP_CALLBACK: case OP_NATIVE:
		return true;
	}
	return false;
}

NativeCode::NativeCode(const Program& program, int index, int end, const vector<int>& results) {
	auto& procedure = program.procedures[index];
	parameter_count = procedure.parameter_count;
	ranges.resize(procedure.register_count);
	shared_count = procedure.register_count;

	for (int i = procedure.address; i < end; i++) {
		NativeInstruction it;
		(ByteCode&)it = program.code[i];
		if (it.instruction >= OP_ADD_S8) {
			it.typed = (it.instruction - OP_ADD_S8) % TYPED_COUNT;
			it.kind = (ValueKind)((it.instruction - OP_ADD_S8) / TYPED_COUNT);
		}
		if (it.instruction == OP_CHECK_INDEX && it.b < 0) {
			it.constant = true;
			it.value = it.imm._s64;
		}
		if (is_jump(it)) it.imm._s64 -= procedure.address;
		if (it.instruction == OP_CALL || it.instruction == OP_CALL_FOREIGN || it.instruction == OP_CALL_VALUE || it.instruction == OP_ASM || it.instruction == OP_RETURN)
			for (int q = 0; q < it.b; q++) it.arguments.push_back(it.a + q);
		if (it.instruction == OP_CALL)
			for (int q = 0; q < results[(size_t)it.imm._s64]; q++) it.results.push_back(it.r + q);
		if (it.instruction == OP_CALL_VALUE)
			for (int q = 0; q < it.imm._s64; q++) it.results.push_back(it.r + q);
		if (it.instruction == OP_ASM)
			for (int q = 0; q < program.asms[(size_t)it.imm._s64].result_count; q++) it.results.push_back(it.r + q);
		code.push_back(it);
	}

	has_notes = program.follows_variables;
	for (auto& it : procedure.notes) {
		auto& code_it = code[it.place - procedure.address];
		int& row = it.is_behind ? code_it.behind : code_it.before;
		row = notes.join(row, notes.add(it.note));
	}

	find_blocks();
	use_constants();
	find_blocks(); //some jumps are gone
	remove_unreachable();
	find_live();
	kept.assign(procedure.register_count, false);
	if (program.with_variables) {
		for (auto& it : procedure.variables) if (it.in_register) kept[it.index] = true;
	}
	else {
		use_originals();
		do find_live(); while (remove_useless());
		split_registers();
	}
	fuse_jumps();
	find_live();
	find_ranges();
	if (has_notes) keep_variables(procedure);
	keep_registers();
}

//Debugger can read them any time
void NativeCode::keep_registers() {
	for (int i = 0; i < (int)kept.size(); i++) {
		if (!kept[i]) continue;
		ranges[i].first = i < parameter_count ? -1 : 0;
		ranges[i].last = (int)code.size();
	}
	kept.resize(ranges.size(), false);
}

//Register with variable isn't used for anything else until the variable ends or has other value, so debugger sees it also when the program doesn't need it.
//It goes through the code only as it's written, places of variables are found exactly later
void NativeCode::keep_variables(const ProcedureCode& procedure) {
	struct Noted { int reg, place; };
	map<tuple<int, int, int>, Noted> noted;	//by part of variable
	auto finish = [&](int variable, const Noted& it, int place) {
		if (it.reg < 0) return;
		auto& range = ranges[it.reg];
		range.first = min(range.first, it.place);
		range.last = max(range.last, min(place, procedure.variables[variable].to - procedure.address));
	};
	auto visit = [&](int row, int place, bool is_first) {
		for (int i = row; i >= 0; i = notes[i].next) {
			auto& it = notes[i];
			auto& last = noted.insert({ make_tuple(it.variable, it.offset, it.size), { -1, 0 } }).first->second;
			finish(it.variable, last, place);
			bool is_parameter = is_first && it.reg < parameter_count;	//its value is from the caller
			last = { it.kind == NOTE_REGISTER ? it.reg : -1, is_parameter ? -1 : place };
		}
	};
	for (int i = 0; i < (int)code.size(); i++) {
		visit(code[i].before, i, i < blocks[0].end);
		visit(code[i].behind, i, false);
	}
	for (auto& it : noted) finish(get<0>(it.first), it.second, (int)code.size());
}

//The instruction doesn't write the register any more
void NativeCode::move_notes(int block, int place, int reg, NoteKind kind, int new_reg, long long number) {
	if (!has_notes) return;
	notes.move(code, blocks, block, place, reg, { -1, kind, 0, 0, new_reg, number },
		[](NativeInstruction& it, const Visitor& visit) { visit_results(it, visit); }, [&](int block) { return !is_target[blocks[block].start]; });
}

//Goes through the code as it runs and remembers where are the variables just now. When there are more ways to the block, it must be the same in all of them
vector<NativeCode::Place> NativeCode::find_places(const vector<int>& homes, const vector<CodeRange>& positions) const {
	auto notes = this->notes;
	auto code = this->code;
	struct Part { int variable, offset, size; };
	vector<Part> parts;
	vector<int> part_of(notes.count(), -1);
	vector<long long> numbers;
	vector<int> number_of(notes.count(), -1);
	map<tuple<int, int, int>, int> known_parts;
	map<long long, int> known_numbers;
	auto number_index = [&](long long value) {
		auto number = known_numbers.insert({ value, (int)numbers.size() });
		if (number.second) numbers.push_back(value);
		return number.first->second;
	};
	auto prepare = [&](int row) {
		for (int i = row; i >= 0; i = notes[i].next) {
			auto& it = notes[i];
			auto found = known_parts.insert({ make_tuple(it.variable, it.offset, it.size), (int)parts.size() });
			if (found.second) parts.push_back({ it.variable, it.offset, it.size });
			part_of[i] = found.first->second;
			if (it.kind == NOTE_NUMBER) number_of[i] = number_index(it.number);
		}
	};
	for (auto& it : code) {
		prepare(it.before);
		prepare(it.behind);
	}
	if (parts.empty()) return {};

	int home_count = 0;
	for (int home : homes) home_count = max(home_count, home + 1);
	int part_count = (int)parts.size();
	const int NOWHERE = -1, IN_MEMORY = home_count, NUMBERS = home_count + 1;	//lower ones are homes
	//First are the parts and where they are, then homes and which register has value there, then homes and which number is there
	typedef vector<int> State;
	auto home_of = [&](int reg) { return reg >= 0 && reg < (int)homes.size() ? homes[reg] : -1; };
	auto apply = [&](State& state, int row) {
		for (int i = row; i >= 0; i = notes[i].next) {
			auto& it = notes[i];
			int place = NOWHERE;
			if (it.kind == NOTE_MEMORY) place = IN_MEMORY;
			else if (it.kind == NOTE_NUMBER) place = NUMBERS + number_of[i];
			else if (it.kind == NOTE_REGISTER) {
				int home = home_of(it.reg);
				if (home >= 0 && state[part_count + home] == it.reg) place = home;
			}
			state[part_of[i]] = place;
		}
	};
	auto change = [&](State& state, NativeInstruction& it) {
		int number = -1;
		if (it.typed < 0 && it.instruction == OP_CONST && (it.b == CONSTANT_NUMBER || it.b == CONSTANT_FLOAT || it.b == CONSTANT_DOUBLE)) number = number_index(it.imm._s64);
		else if (it.typed < 0 && it.instruction == OP_MOVE && home_of(it.a) >= 0) number = state[part_count + home_count + home_of(it.a)];
		visit_results(it, [&](int& reg) {
			int home = home_of(reg);
			if (home < 0) return;
			bool is_same = it.typed < 0 && it.instruction == OP_MOVE && home_of(it.a) == home;	//value stays there
			int& known = state[part_count + home_count + home];
			if (!is_same) for (int i = 0; i < part_count; i++) if (state[i] == home) state[i] = known == -1 ? NOWHERE : NUMBERS + known;	//variable with number has it also then
			state[part_count + home] = reg;
			known = number;
		});
	};

	vector<State> starts(blocks.size());	//empty is for blocks where nobody came yet
	starts[0].assign(part_count + home_count * 2, -1);
	for (int i = 0; i < parameter_count; i++) if (ranges[i].first == -1 && home_of(i) >= 0) starts[0][part_count + homes[i]] = i;
	auto come = [&](int block, const State& state) {
		auto& start = starts[block];
		if (start.empty()) { start = state; return true; }
		bool is_changed = false;
		for (size_t i = 0; i < start.size(); i++) if (start[i] != state[i] && start[i] != -1) { start[i] = -1; is_changed = true; }
		return is_changed;
	};
	for (bool changed = true; changed;) {
		changed = false;
		for (int b = 0; b < (int)blocks.size(); b++) {
			if (starts[b].empty()) continue;
			State state = starts[b];
			for (int i = blocks[b].start; i < blocks[b].end; i++) {
				apply(state, code[i].before);
				change(state, code[i]);
				if (i == blocks[b].end - 1 && !code[i].removed && is_jump(code[i])) changed |= come(blocks[b].next[0], state);
				apply(state, code[i].behind);
			}
			for (int next : blocks[b].next) if (next == b + 1) changed |= come(next, state);
		}
	}

	vector<Place> result;
	State state(part_count, NOWHERE);
	vector<size_t> opened(part_count, 0);
	auto set = [&](const State& next, size_t position) {
		for (int i = 0; i < part_count; i++) {
			int place = next[i];
			if (parts[i].size > 0 && place >= 0 && place < home_count && next[part_count + home_count + place] != -1) place = NUMBERS + next[part_count + home_count + place];	//so struct with only numbers is whole
			if (state[i] == place) continue;
			if (state[i] != NOWHERE && position > opened[i]) {
				Place place = { parts[i].variable, parts[i].offset, parts[i].size, NOTE_REGISTER, state[i], opened[i], position };
				if (state[i] == IN_MEMORY) place.kind = NOTE_MEMORY;
				else if (state[i] >= NUMBERS) { place.kind = NOTE_NUMBER; place.value = numbers[state[i] - NUMBERS]; }
				result.push_back(place);
			}
			state[i] = place;
			opened[i] = position;
		}
	};
	const State nothing(part_count, NOWHERE);
	for (int b = 0; b < (int)blocks.size(); b++) {
		if (starts[b].empty()) continue;
		State now = starts[b];
		for (int i = blocks[b].start; i < blocks[b].end; i++) {
			apply(now, code[i].before);
			set(now, positions[i].start);
			change(now, code[i]);
			set(!code[i].removed && code[i].typed < 0 && code[i].instruction == OP_RETURN ? nothing : now, positions[i].change);
			apply(now, code[i].behind);
			if (!code[i].removed && code[i].typed < 0 && (code[i].instruction == OP_RETURN || code[i].instruction == OP_JUMP)) continue;	//nobody is behind it
			set(now, positions[i].end);
		}
	}
	set(nothing, positions.back().end);
	return result;
}

void NativeCode::find_blocks() {
	int count = (int)code.size();
	is_target.assign(count + 1, false);
	vector<bool> starts(count + 1, false);
	starts[0] = true;
	for (int i = 0; i < count; i++) {
		auto& it = code[i];
		if (it.removed) continue;
		if (is_jump(it)) {
			is_target[(size_t)it.imm._s64] = true;
			starts[(size_t)it.imm._s64] = true;
		}
		if (is_jump(it) || it.instruction == OP_RETURN || it.instruction == OP_NO_RETURN) starts[i + 1] = true;
	}

	blocks.clear();
	vector<int> block_of(count + 1);
	for (int i = 0; i < count; i++) {
		if (starts[i]) blocks.push_back({ i, i });
		blocks.back().end = i + 1;
		block_of[i] = (int)blocks.size() - 1;
	}

	for (auto& block : blocks) {
		auto& last = code[block.end - 1];
		bool continues = true;
		if (!last.removed) {
			if (is_jump(last)) block.next.push_back(block_of[(size_t)last.imm._s64]);
			continues = last.instruction != OP_JUMP && last.instruction != OP_RETURN && last.instruction != OP_NO_RETURN;
		}
		if (continues && block.end < count) block.next.push_back(block_of[block.end]);
	}
}

void NativeCode::remove_unreachable() {
	vector<bool> reachable(blocks.size(), false);
	vector<int> waiting = { 0 };
	while (!waiting.empty()) {
		int index = waiting.back();
		waiting.pop_back();
		if (reachable[index]) continue;
		reachable[index] = true;
		for (int next : blocks[index].next) waiting.push_back(next);
	}
	for (size_t i = 0; i < blocks.size(); i++) {
		if (reachable[i]) continue;
		for (int q = blocks[i].start; q < blocks[i].end; q++) {
			code[q].removed = true;
			code[q].before = code[q].behind = -1;
		}
		blocks[i].next.clear();
	}
}

//Known number can be directly in the instruction
void NativeCode::use_constants() {
	for (auto& block : blocks) {
		unordered_map<int, long long> known;
		for (int i = block.start; i < block.end; i++) {
			auto& it = code[i];
			auto use = [&](int reg) {
				auto found = known.find(reg);
				if (found == known.end() || found->second != (int)found->second) return;
				it.constant = true;
				it.value = found->second;
			};

			if (it.typed == TYPED_FROM_INT && !is_float_kind(it.kind) && known.count(it.a)) {
				long long value = known[it.a];
				int unused_bits = 64 - kind_size(it.kind) * 8;
				if (is_signed_kind(it.kind)) value = (long long)((unsigned long long)value << unused_bits) >> unused_bits;
				else value = (long long)((unsigned long long)value << unused_bits >> unused_bits);
				it.typed = -1;
				it.instruction = OP_CONST;
				it.imm._s64 = value;
				it.a = it.b = -1;
			}
			else if (it.typed >= 0 && !is_float_kind(it.kind)) {
				if (it.typed <= TYPED_LE) {
					bool can_swap = it.typed == TYPED_ADD || it.typed == TYPED_MUL || it.typed == TYPED_BIT_AND || it.typed == TYPED_BIT_OR || it.typed == TYPED_BIT_XOR
						|| it.typed == TYPED_EQ || it.typed == TYPED_NE;
					if (can_swap && known.count(it.a) && !known.count(it.b)) swap(it.a, it.b);
					use(it.b);
					if (it.constant && it.value == 0 && (it.typed == TYPED_DIV || it.typed == TYPED_MOD)) it.constant = false;
					if (is_without_change(it)) {
						it.typed = -1;
						it.instruction = OP_MOVE;
						it.constant = false;
						it.b = -1;
					}
				}
				else if (it.typed == TYPED_STORE) use(it.a);
			}
			else if (it.instruction == OP_OFFSET) {
				use(it.b);
				if (it.constant && it.value * it.imm._s64 != (int)(it.value * it.imm._s64)) it.constant = false;
			}
			else if (it.instruction == OP_MOVE && known.count(it.a)) {
				it.instruction = OP_CONST;
				it.imm._s64 = known[it.a];
				it.a = it.b = -1;
			}
			else if ((it.instruction == OP_JUMP_IF || it.instruction == OP_JUMP_IF_NOT) && known.count(it.a)) {
				if ((known[it.a] != 0) == (it.instruction == OP_JUMP_IF)) {
					it.instruction = OP_JUMP;
					it.behind = -1;
				}
				else it.removed = true;
			}

			visit_results(it, [&](int reg) { known.erase(reg); });
			bool is_number = it.b != CONSTANT_STRING && it.b != CONSTANT_DATA;
			if (it.typed < 0 && it.instruction == OP_CONST && is_number) known[it.r] = it.imm._s64;
		}
	}
}

NativeCode::Set NativeCode::live_before(const Block& block) {
	Set live = block.live;
	for (int i = block.end - 1; i >= block.start; i--) {
		visit_results(code[i], [&](int reg) { if (reg < shared_count) live[reg] = false; });
		visit_uses(code[i], [&](int reg) { if (reg < shared_count) live[reg] = true; });
	}
	return live;
}

//Which registers will be still read
void NativeCode::find_live() {
	vector<Set> before(blocks.size(), Set(shared_count, false));
	for (auto& block : blocks) block.live.assign(shared_count, false);

	for (bool changed = true; changed;) {
		changed = false;
		for (int i = (int)blocks.size() - 1; i >= 0; i--) {
			auto& block = blocks[i];
			for (int next : block.next)
				for (int reg = 0; reg < shared_count; reg++) if (before[next][reg]) block.live[reg] = true;
			auto live = live_before(block);
			if (live != before[i]) {
				before[i] = live;
				changed = true;
			}
		}
	}
}

bool NativeCode::remove_useless() {
	bool changed = false;
	for (auto& block : blocks) {
		Set live = block.live;
		for (int i = block.end - 1; i >= block.start; i--) {
			auto& it = code[i];
			if (it.removed) continue;

			if (is_pure(it) && (!live[it.r] || (it.instruction == OP_MOVE && it.a == it.r))) {
				it.removed = true;
				changed = true;
				bool is_number = it.typed < 0 && it.instruction == OP_CONST && (it.b == CONSTANT_NUMBER || it.b == CONSTANT_FLOAT || it.b == CONSTANT_DOUBLE);
				bool is_move = it.typed < 0 && it.instruction == OP_MOVE;
				int index = (int)(&block - blocks.data());
				if (!is_move) move_notes(index, i, it.r, is_number ? NOTE_NUMBER : NOTE_LOST, -1, is_number ? it.imm._s64 : 0);
				else if (it.a != it.r) move_notes(index, i, it.r, NOTE_REGISTER, it.a);
				continue;
			}

			// t = a + b; x = t;   ->   x = a + b;
			if (it.typed < 0 && it.instruction == OP_MOVE && !live[it.a]) {
				int previous = i - 1;
				while (previous >= block.start && code[previous].removed) previous--;
				if (previous >= block.start && (is_pure(code[previous]) || code[previous].typed >= 0) && code[previous].typed != TYPED_STORE
					&& code[previous].r == it.a) {
					code[previous].r = it.r;
					if (has_notes) {
						for (int q = previous; q <= i; q++) {
							for (int row : { q > previous ? code[q].before : -1, q < i ? code[q].behind : -1 }) {
								notes.replace(row, it.r, { -1, NOTE_LOST });
								notes.replace(row, it.a, { -1, NOTE_REGISTER, 0, 0, it.r });
							}
						}
						move_notes((int)(&block - blocks.data()), i, it.a, NOTE_REGISTER, it.r);
					}
					it.removed = true;
					changed = true;
					continue;
				}
			}

			visit_results(it, [&](int reg) { live[reg] = false; });
			visit_uses(it, [&](int reg) { live[reg] = true; });
		}
	}
	return changed;
}

//x = y; z = x + 1;   ->   z = y + 1;   only when x isn't needed in next blocks
void NativeCode::use_originals() {
	for (auto& block : blocks) {
		unordered_map<int, int> originals;
		for (int i = block.start; i < block.end; i++) {
			auto& it = code[i];
			if (it.removed) continue;
			visit_uses(it, [&](int& reg) {
				auto found = originals.find(reg);
				if (found != originals.end()) reg = found->second;
			});
			visit_results(it, [&](int reg) {
				originals.erase(reg);
				for (auto copy = originals.begin(); copy != originals.end();) copy = copy->second == reg ? originals.erase(copy) : next(copy);
			});
			if (it.typed < 0 && it.instruction == OP_MOVE && it.a != it.r && !block.live[it.r]) originals[it.r] = it.a;
		}
	}
}

//Bytecode uses the same register for many temporary values. Every value which doesn't leave its block gets its own register,
//so it occupies register of the processor only when it's needed
void NativeCode::split_registers() {
	int count = shared_count;
	for (auto& block : blocks) {
		Set is_leaving = block.live;
		vector<vector<bool>> is_local(block.end - block.start);
		for (int i = block.end - 1; i >= block.start; i--) {
			visit_results(code[i], [&](int reg) {
				is_local[i - block.start].push_back(!is_leaving[reg]);
				is_leaving[reg] = false;
			});
		}

		unordered_map<int, int> names;
		for (int i = block.start; i < block.end; i++) {
			visit_uses(code[i], [&](int& reg) {
				auto found = names.find(reg);
				if (found != names.end()) reg = found->second;
			});
			size_t index = 0;
			visit_results(code[i], [&](int& reg) {
				if (is_local[i - block.start][index++]) {
					names[reg] = count;
					move_notes((int)(&block - blocks.data()), i, reg, NOTE_REGISTER, count);
					reg = count++;
				}
				else names.erase(reg);
			});
		}
	}
	ranges.resize(count);
}

void NativeCode::fuse_jumps() {
	for (auto& block : blocks) {
		int last = block.end - 1;
		auto& jump = code[last];
		if (jump.removed || jump.typed >= 0 || (jump.instruction != OP_JUMP_IF && jump.instruction != OP_JUMP_IF_NOT) || is_live_after(block, jump.a)) continue;
		if (jump.a < (int)kept.size() && kept[jump.a]) continue;
		int previous = last - 1;
		while (previous >= block.start && code[previous].removed) previous--;
		if (previous < block.start || !is_comparison(code[previous]) || code[previous].r != jump.a) continue;
		if (is_float_kind(code[previous].kind) && (code[previous].typed == TYPED_EQ || code[previous].typed == TYPED_NE)) continue; //these need two jumps because of NaN
		move_notes((int)(&block - blocks.data()), previous, jump.a);	//it will not be in any register
		code[previous].fused = true;
		jump.fused = true;
	}
}

//Other instructions which only move the value work with both kinds of registers
vector<bool> NativeCode::find_floats() const {
	vector<bool> floats(ranges.size(), false), others(ranges.size(), false);
	auto mark = [&](int reg, bool is_float) { (is_float ? floats : others)[reg] = true; };
	for (auto& it : code) {
		if (it.removed) continue;
		bool is_float = is_float_kind(it.kind);
		if (it.typed == TYPED_LOAD) {
			mark(it.a, false);
			if (is_float) mark(it.r, true);
		}
		else if (it.typed == TYPED_STORE) {
			mark(it.r, false);
			if (is_float && !it.constant) mark(it.a, true);
		}
		else if (it.typed == TYPED_FROM_INT || it.typed == TYPED_FROM_F32 || it.typed == TYPED_FROM_F64) {
			mark(it.a, it.typed != TYPED_FROM_INT);
			mark(it.r, is_float);
		}
		else if (it.typed >= 0 && is_float) {
			bool is_comparison = it.typed == TYPED_EQ || it.typed == TYPED_NE || it.typed == TYPED_LT || it.typed == TYPED_LE;
			mark(it.a, true);
			mark(it.b, true);
			if (!it.fused) mark(it.r, !is_comparison);
		}
		else if (it.typed < 0 && (it.instruction == OP_U64_TO_F32 || it.instruction == OP_U64_TO_F64)) {
			mark(it.a, false);
			mark(it.r, true);
		}
		else {
			bool is_moving = it.typed < 0 && (it.instruction == OP_MOVE || (it.instruction == OP_CONST && it.b != CONSTANT_STRING && it.b != CONSTANT_DATA)
				|| it.instruction == OP_CALL || it.instruction == OP_CALL_VALUE || it.instruction == OP_CALL_FOREIGN || it.instruction == OP_ASM || it.instruction == OP_RETURN);
			if (is_moving) continue;
			auto visit = [&](int reg) { mark(reg, false); };
			visit_uses(const_cast<NativeInstruction&>(it), visit);
			visit_results(const_cast<NativeInstruction&>(it), visit);
		}
	}
	for (size_t i = 0; i < floats.size(); i++) if (others[i]) floats[i] = false;
	return floats;
}

void NativeCode::find_ranges() {
	vector<int> depth(code.size() + 1, 0);
	for (int i = 0; i < (int)code.size(); i++) {
		if (code[i].removed || !is_jump(code[i]) || code[i].imm._s64 > i) continue;
		for (int q = (int)code[i].imm._s64; q <= i; q++) depth[q]++;
	}

	auto extend = [&](int reg, int place) {
		ranges[reg].first = min(ranges[reg].first, place);
		ranges[reg].last = max(ranges[reg].last, place);
	};
	for (size_t i = 0; i < blocks.size(); i++) {
		auto& block = blocks[i];
		auto live = live_before(block);
		for (int reg = 0; reg < shared_count; reg++) {
			if (live[reg]) extend(reg, i == 0 ? -1 : block.start);
			if (block.live[reg]) extend(reg, block.end - 1);
		}
		for (int q = block.start; q < block.end; q++) {
			double weight = pow(10.0, min(depth[q], 6));
			auto visit = [&](int reg) {
				extend(reg, q);
				ranges[reg].weight += weight;
			};
			visit_uses(code[q], visit);
			visit_results(code[q], visit);
		}
	}
}
