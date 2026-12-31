#include "BytecodeOptimizer.h"

const int MAX_KNOWN = 48;		//how many instructions are compared, so long blocks aren't slow
const int MAX_DISTANCE = 16;
const int MAX_ROUNDS = 3;
const int MAX_MEMBERS = 12;		//bigger variables stay in memory
const int MAX_COPIED = 4;		//copy of more members at once is faster from memory
const int MAX_MOVED = 6;		//computations before one loop, there are few registers
const int MAX_DEPTH = 4;		//of one computation
const int MAX_CONDITION = 5;	//longer one isn't copied to the end of the loop
const int MAX_PLACED = 12;		//bigger procedures are called, moving of values isn't counted
const int MAX_PLACED_CODE = 48;	//all instructions

// ---------------------------------------------------------------- registers of instructions

//Registers which it reads. Row of arguments must stay together, so only one argument can be changed
template<class F>
void BytecodeOptimizer::visit_uses(ByteCode& it, F visit) {
	int type = typed(it);
	if (type >= 0) {
		if (type == TYPED_STORE) visit(it.r);
		visit(it.a);
		if (type <= TYPED_LE) visit(it.b);
		return;
	}
	switch (it.instruction) {
	case OP_CONST: case OP_LOCAL_ADDRESS: case OP_GLOBAL_ADDRESS: case OP_JUMP: case OP_NO_RETURN: case OP_CALLBACK: case OP_NATIVE: case OP_MEMORY:
		break;
	case OP_ZERO:
		visit(it.r);
		break;
	case OP_COPY:
		visit(it.r);
		visit(it.a);
		break;
	case OP_OFFSET: case OP_STRING_EQ:
		visit(it.a);
		visit(it.b);
		break;
	case OP_CHECK_INDEX:
		visit(it.a);
		if (it.b >= 0) visit(it.b);
		break;
	case OP_CALL: case OP_CALL_FOREIGN: case OP_CALL_VALUE: case OP_ASM: case OP_RETURN:
		if (it.b == 1) visit(it.a);
		else for (int i = 0; i < it.b; i++) {
			int reg = it.a + i;
			visit(reg);
		}
		break;
	default:
		visit(it.a);
	}
}

//Registers which it changes
template<class F>
void BytecodeOptimizer::visit_results(ByteCode& it, F visit) {
	int type = typed(it);
	if (type >= 0) {
		if (type != TYPED_STORE && type != TYPED_PRINT) visit(it.r);
		return;
	}
	switch (it.instruction) {
	case OP_CONST: case OP_MOVE: case OP_U64_TO_F32: case OP_U64_TO_F64: case OP_NOT: case OP_STRING_EQ: case OP_STRING_FROM_C:
	case OP_LOCAL_ADDRESS: case OP_GLOBAL_ADDRESS: case OP_OFFSET: case OP_CALLBACK: case OP_NATIVE: case OP_MALLOC: case OP_CATCH_TEXT:
		visit(it.r);
		break;
	case OP_CALL_FOREIGN:
		if (it.r < procedure->register_count) visit(it.r); //result doesn't have to have place
		break;
	case OP_CALL: case OP_CALL_VALUE: case OP_ASM: {
		int count = it.instruction == OP_CALL_VALUE ? (int)it.imm._s64 : it.instruction == OP_ASM ? program.asms[(size_t)it.imm._s64].result_count : results[(size_t)it.imm._s64];
		if (count == 1) visit(it.r);
		else for (int i = 0; i < count; i++) {
			int reg = it.r + i;
			visit(reg);
		}
		break;
	}
	}
}

//Without result it does nothing. Reading of memory can end with error, division too
bool BytecodeOptimizer::is_pure(const ByteCode& it) {
	int type = typed(it);
	if (type == TYPED_DIV || type == TYPED_MOD) return is_float_kind(kind(it));
	if (type >= 0) return type != TYPED_LOAD && type != TYPED_STORE && type != TYPED_PRINT;
	switch (it.instruction) {
	case OP_CONST: case OP_MOVE: case OP_U64_TO_F32: case OP_U64_TO_F64: case OP_NOT: case OP_LOCAL_ADDRESS: case OP_GLOBAL_ADDRESS:
	case OP_OFFSET: case OP_CALLBACK: case OP_NATIVE:
		return true;
	}
	return false;
}

// ---------------------------------------------------------------- program

void BytecodeOptimizer::optimize() {
	int count = (int)program.procedures.size();
	vector<int> ends(count, (int)program.code.size()); //procedures are one after another
	for (int i = 0; i + 1 < count; i++) ends[i] = program.procedures[i + 1].address;
	for (int i = 0; i < count; i++) {
		int returned = 0;
		for (int q = program.procedures[i].address; q < ends[i]; q++)
			if (program.code[q].instruction == OP_RETURN) returned = max(returned, program.code[q].b);
		results.push_back(returned);
	}
	small_codes.resize(count);
	if (!program.follows_variables) //debugger would not see them
		for (int i = 0; i < count; i++) {
			if (i == program.join_procedure || i == program.concat_procedure || program.text_procedures.count(i)) continue; //join_texts must see their calls
			auto& called = program.procedures[i];
			if (can_be_placed(called, ends[i])) small_codes[i].assign(program.code.begin() + called.address, program.code.begin() + ends[i]);
			for (auto& it : small_codes[i]) if (is_jump(it)) it.imm._s64 -= called.address;
		}

	vector<ByteCode> result;
	result.reserve(program.code.size());
	for (int i = 0; i < count; i++) optimize(i, ends[i], result);
	program.code = move(result);
}

void BytecodeOptimizer::optimize(int index, int end, vector<ByteCode>& result) {
	procedure = &program.procedures[index];
	int start = procedure->address;
	code.clear();
	for (int i = start; i < end; i++) {
		Instruction it;
		(ByteCode&)it = program.code[i];
		it.origin = i - start;
		if (is_jump(it)) it.imm._s64 -= start;
		code.push_back(it);
	}
	int memory_size = procedure->memory_size;
	place_small();
	int bigger_size = procedure->memory_size;

	if (program.follows_variables) start_notes();
	clean_jumps();
	move_to_registers();
	for (int round = 0; round < MAX_ROUNDS; round++) {
		find_blocks();
		find_live();
		for (auto& block : blocks) number_values(block);
		compact();
		while (remove_useless());

		find_blocks();
		find_live();
		bool joined = false;
		for (auto& block : blocks) joined |= join_texts(block);
		if (joined) {
			compact();
			while (remove_useless());
		}
		bool changed = clean_jumps();
		changed |= move_to_registers();
		if (!changed) break; //blocks are the same, there is nothing new to find
	}
	move_constants();
	move_computations();
	turn_loops();
	if (procedure->memory_size == bigger_size) procedure->memory_size = memory_size; //without places which are only in registers
	for (auto& it : code) {
		if (it.instruction != OP_LOCAL_ADDRESS) continue;
		for (auto& area : areas) if (it.imm._s64 >= area.start && it.imm._s64 < area.end) procedure->memory_size = max(procedure->memory_size, area.end);
	}

	//Variables have places in the original code
	vector<int> places(end - start + 1, (int)code.size());
	for (int i = (int)code.size() - 1; i >= 0; i--) places[code[i].origin] = i;
	for (int i = end - start - 1; i >= 0; i--) places[i] = min(places[i], places[i + 1]);
	int new_start = (int)result.size();
	for (auto& it : procedure->variables)
		for (int* place : { &it.from, &it.ready, &it.to }) if (*place >= 0) *place = places[*place - start] + new_start;

	if (program.follows_variables) save_notes(new_start);
	procedure->address = new_start;
	for (auto& it : code) {
		if (is_jump(it)) it.imm._s64 += new_start;
		result.push_back(it);
	}
}

// ---------------------------------------------------------------- small procedures

//Error must show also who called the procedure, so nothing in it can fail
bool BytecodeOptimizer::can_be_placed(const ProcedureCode& called, int end) {
	int count = end - called.address;
	if (count > MAX_PLACED_CODE) return false;
	enum Kind { ANY, ADDRESS, NOT_ZERO };	//only for registers which are set once
	vector<int> sets(called.register_count, 0);
	vector<Kind> kinds(called.register_count, ANY);
	for (int i = 0; i < called.parameter_count; i++) {
		sets[i]++;
		if (i < (int)called.is_address.size() && called.is_address[i]) kinds[i] = ADDRESS;
	}
	vector<bool> is_target(count + 1, false);
	for (int i = 0; i < count; i++) {
		auto it = program.code[called.address + i];
		if (is_jump(it)) {
			if (it.imm._s64 <= called.address + i) return false; //loop
			is_target[(size_t)(it.imm._s64 - called.address)] = true;
		}
		if (it.instruction >= OP_CALL && it.instruction <= OP_ASM) return false;
		visit_results(it, [&](int& reg) { sets[reg]++; });
	}

	auto is_kind = [&](int reg, Kind kind) { return sets[reg] == 1 && kinds[reg] == kind; };
	int size = 0;
	for (int i = 0; i < count; i++) {
		auto& it = program.code[called.address + i];
		int type = typed(it);
		if (type >= 0) {
			size++;
			if (type == TYPED_PRINT || (type == TYPED_LOAD && !is_kind(it.a, ADDRESS)) || (type == TYPED_STORE && !is_kind(it.r, ADDRESS))) return false;
			if ((type == TYPED_DIV || type == TYPED_MOD) && !is_float_kind(kind(it)) && !is_kind(it.b, NOT_ZERO)) return false;
			continue;
		}
		switch (it.instruction) {
		case OP_CONST:
			if (it.b == CONSTANT_NUMBER && it.imm._s64 != 0) kinds[it.r] = NOT_ZERO;
			break;
		case OP_MOVE:
			if (sets[it.a] == 1) kinds[it.r] = kinds[it.a];
			break;
		case OP_LOCAL_ADDRESS: case OP_GLOBAL_ADDRESS:
			kinds[it.r] = ADDRESS;
			break;
		case OP_COPY:
			if (!is_kind(it.r, ADDRESS) || !is_kind(it.a, ADDRESS)) return false;
			break;
		case OP_ZERO:
			if (!is_kind(it.r, ADDRESS)) return false;
			break;
		case OP_NO_RETURN: {
			if (i == 0 || is_target[i]) return false;
			auto last = program.code[called.address + i - 1].instruction;
			if (last != OP_RETURN && last != OP_JUMP) return false;
			break;
		}
		case OP_JUMP: case OP_RETURN:
			break;
		case OP_NOT: case OP_JUMP_IF: case OP_JUMP_IF_NOT: case OP_U64_TO_F32: case OP_U64_TO_F64: case OP_OFFSET:
			size++;
			break;
		default:
			return false;
		}
	}
	return size <= MAX_PLACED && !is_target[count];
}

//Every procedure has only one place for registers and memory of the called one, it doesn't need them after the call
void BytecodeOptimizer::place_small() {
	areas.clear();
	struct Place { int registers, memory; };
	map<int, Place> used;
	vector<Instruction> changed;
	vector<int> places;
	vector<int> jumps;		//the ones which were there
	for (auto& it : code) {
		places.push_back((int)changed.size());
		if (is_jump(it)) jumps.push_back((int)changed.size());
		int index = it.instruction == OP_CALL ? (int)it.imm._s64 : -1;
		if (index < 0 || small_codes[index].empty() || program.procedures[index].is_runtime != procedure->is_runtime || it.b != program.procedures[index].parameter_count) {
			changed.push_back(it);
			continue;
		}
		auto& called = program.procedures[index];
		auto& body = small_codes[index];
		if (!used.count(index)) {
			int memory = (procedure->memory_size + 15) / 16 * 16;
			used[index] = { procedure->register_count, memory };
			procedure->register_count += called.register_count;
			if (called.memory_size > 0) {
				procedure->memory_size = memory + called.memory_size;
				areas.push_back({ memory, procedure->memory_size });
			}
		}
		auto place = used[index];

		int last = (int)body.size() - 1;
		if (body[last].instruction == OP_NO_RETURN) last--;
		vector<int> positions;
		int next = (int)changed.size() + it.b;
		for (int i = 0; i <= last; i++) {
			positions.push_back(next);
			next += body[i].instruction == OP_RETURN ? body[i].b + (i < last) : body[i].instruction != OP_NO_RETURN;
		}
		auto add = [&](const ByteCode& from) {
			Instruction added;
			(ByteCode&)added = from;
			added.token = it.token;
			added.origin = it.origin;
			changed.push_back(added);
		};
		auto add_move = [&](int to, int from) { add({ OP_MOVE, to, from, -1 }); };
		for (int i = 0; i < it.b; i++) add_move(place.registers + i, it.a + i);
		for (int i = 0; i <= last; i++) {
			auto from = body[i];
			if (from.instruction == OP_NO_RETURN) continue;
			if (from.instruction == OP_RETURN) {
				for (int q = 0; q < from.b; q++) add_move(it.r + q, place.registers + from.a + q);
				if (i == last) continue;
				from = { OP_JUMP, -1, -1, -1 };
				from.imm._s64 = next;
			}
			else {
				int type = typed(from);
				bool has_a = type >= 0 || (from.instruction != OP_CONST && from.instruction != OP_LOCAL_ADDRESS && from.instruction != OP_GLOBAL_ADDRESS && from.instruction != OP_ZERO && from.instruction != OP_JUMP);
				if (has_a) from.a += place.registers;
				if ((type >= 0 && type <= TYPED_LE) || from.instruction == OP_OFFSET) from.b += place.registers;
				if (is_jump(from)) from.imm._s64 = positions[(size_t)from.imm._s64];
				else from.r += place.registers;
				if (from.instruction == OP_LOCAL_ADDRESS) from.imm._s64 += place.memory;
			}
			add(from);
		}
	}
	places.push_back((int)changed.size());
	if (used.empty()) return;
	for (int i : jumps) changed[i].imm._s64 = places[(size_t)changed[i].imm._s64];
	code = move(changed);
}

// ---------------------------------------------------------------- variables for debugger

void BytecodeOptimizer::add_note(int& row, int variable, NoteKind kind, int offset, int size, int reg) {
	row = notes.join(row, notes.add({ variable, kind, offset, size, reg, 0 }));
}

//Variable is in its register or memory from the place where it's ready, register has new value behind every instruction which changes it
void BytecodeOptimizer::start_notes() {
	notes.clear();
	auto& all = procedure->variables;
	map<int, vector<int>> owners;	//variables by register
	for (int i = 0; i < (int)all.size(); i++) {
		auto& it = all[i];
		if (it.from >= it.to) continue;
		int ready = it.ready - procedure->address;
		if (ready < (int)code.size()) add_note(code[ready].before, i, it.in_register ? NOTE_REGISTER : NOTE_MEMORY, 0, 0, it.index);
		if (it.in_register) owners[it.index].push_back(i);
	}
	for (int i = 0; i < (int)code.size(); i++) {
		int place = procedure->address + i;
		visit_results(code[i], [&](int& reg) {
			auto found = owners.find(reg);
			if (found == owners.end()) return;
			for (int owner : found->second) if (place >= all[owner].from && place < all[owner].to) add_note(code[i].behind, owner, NOTE_REGISTER, 0, 0, reg);
		});
	}
}

void BytecodeOptimizer::save_notes(int start) {
	for (int i = 0; i < (int)code.size(); i++) {
		for (int note = code[i].before; note >= 0; note = notes[note].next) if (notes[note].variable >= 0) procedure->notes.push_back({ start + i, false, notes[note] });
		for (int note = code[i].behind; note >= 0; note = notes[note].next) if (notes[note].variable >= 0) procedure->notes.push_back({ start + i, true, notes[note] });
	}
}

//The instruction doesn't write the register any more
void BytecodeOptimizer::move_notes(const Block& block, int place, int reg, NoteKind kind, int new_reg, long long number) {
	if (!program.follows_variables) return;
	notes.move(code, blocks, (int)(&block - blocks.data()), place, reg, { -1, kind, 0, 0, new_reg, number },
		[&](Instruction& it, auto visit) { visit_results(it, visit); }, [&](int block) { return blocks[block].continues; });
}

//New jump goes over the instruction directly to the place
void BytecodeOptimizer::skip_notes(int skipped, int place) {
	if (!program.follows_variables || place >= (int)code.size()) return;
	if (place == skipped + 1) code[place].before = notes.join_lost(code[skipped].behind, code[place].before);
	code[place].before = notes.join_lost(code[skipped].before, code[place].before);
}

//Variables whose memory is just now changed to registers have value in more parts
void BytecodeOptimizer::add_member_notes() {
	auto& all = procedure->variables;
	int start = procedure->address;
	vector<bool> is_moved(all.size(), false);
	auto is_part = [&](const VariableInfo& it, int variable, int place) {
		if (it.in_register || variable < 0 || variables[variable].in_memory) return false;
		long long offset = variables[variable].start - it.index;
		return offset >= 0 && offset < it.size && place >= it.from && place < it.to;
	};
	for (int i = 0; i < (int)code.size(); i++) {
		auto& access = accesses[i];
		if (access.target < 0 && access.source < 0) continue;
		auto& it = code[i];
		int place = start + it.origin;
		bool is_store = typed(it) == TYPED_STORE;
		for (int v = 0; v < (int)all.size(); v++) {
			if (is_part(all[v], access.source, place)) is_moved[v] = true;
			if (!is_part(all[v], access.target, place)) continue;
			is_moved[v] = true;
			auto& target = variables[access.target];
			long long from = access.to + (is_store ? it.imm._s64 : 0);
			long long size = is_store ? 1 : it.imm._s64;
			for (auto& member : target.members)
				if (member.offset >= from && member.offset < from + size)
					add_note(it.behind, v, NOTE_REGISTER, (int)(target.start + member.offset) - all[v].index, kind_size(member.kind), member.reg);
		}
	}
	for (int i = 0; i < notes.count(); i++) if (notes[i].kind == NOTE_MEMORY && notes[i].variable >= 0 && is_moved[notes[i].variable]) notes[i].variable = -1;
}

//Really removes the removed instructions and adds new ones before the given places
void BytecodeOptimizer::compact() {
	vector<Instruction> changed;
	vector<int> places, places_in_loop, old_places;
	bool has_notes = program.follows_variables;
	vector<bool> is_target(has_notes ? code.size() + 1 : 0, false);
	if (has_notes) for (auto& it : code) if (is_jump(it) && !it.removed) is_target[(size_t)it.imm._s64] = true;
	int last = -1;			//in this block
	int waiting = -1;		//notes from the start of the block
	for (int i = 0; i < (int)code.size(); i++) {
		if (has_notes && is_target[i]) { //others come here too, they don't know the notes
			notes.lose(waiting);
			last = -1;
		}
		places.push_back((int)changed.size());
		auto found = added.find(i);
		if (found != added.end()) {
			for (auto& bc : found->second) {
				Instruction it;
				(ByteCode&)it = bc;
				it.token = code[i].token;
				it.origin = code[i].origin;
				it.before = waiting;
				waiting = -1;
				last = (int)changed.size();
				changed.push_back(it);
				old_places.push_back(i);
			}
		}
		places_in_loop.push_back((int)changed.size());
		if (code[i].removed) {
			int row = notes.join(code[i].before, code[i].behind);
			if (last >= 0) changed[last].behind = notes.join(changed[last].behind, row);
			else waiting = notes.join(waiting, row);
			continue;
		}
		code[i].before = notes.join(waiting, code[i].before);
		waiting = -1;
		last = (int)changed.size();
		changed.push_back(code[i]);
		old_places.push_back(i);
	}
	places.push_back((int)changed.size());
	for (size_t i = 0; i < changed.size(); i++) {
		auto& it = changed[i];
		if (!is_jump(it)) continue;
		int target = (int)it.imm._s64;
		auto loop = loop_ends.find(target);
		bool is_inside = loop != loop_ends.end() && old_places[i] >= target && old_places[i] <= loop->second;
		it.imm._s64 = is_inside ? places_in_loop[target] : places[target];
	}
	code = move(changed);
	added.clear();
	loop_ends.clear();
}

void BytecodeOptimizer::add_before(int place, Bytecode_Instruction instruction, int r, int a, int b, long long imm) {
	ByteCode it = { instruction, r, a, b };
	it.imm._s64 = imm;
	added[place].push_back(it);
}

// ---------------------------------------------------------------- blocks and jumps

void BytecodeOptimizer::find_blocks() {
	int count = (int)code.size();
	vector<bool> starts(count + 1, false), is_target(count + 1, false);
	starts[0] = true;
	for (int i = 0; i < count; i++) {
		auto& it = code[i];
		if (is_jump(it)) starts[(size_t)it.imm._s64] = is_target[(size_t)it.imm._s64] = true;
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
		if (is_jump(last) && last.imm._s64 < count) block.next.push_back(block_of[(size_t)last.imm._s64]);
		if (last.instruction != OP_JUMP && last.instruction != OP_RETURN && last.instruction != OP_NO_RETURN && block.end < count)
			block.next.push_back(block_of[block.end]);
	}
	for (size_t i = 1; i < blocks.size(); i++) {
		auto last = code[blocks[i - 1].end - 1].instruction;
		blocks[i].continues = !is_target[blocks[i].start] && last != OP_JUMP && last != OP_RETURN && last != OP_NO_RETURN;
	}
}

void BytecodeOptimizer::find_live() {
	int size = procedure->register_count / 64 + 1;
	int count = (int)blocks.size();
	vector<Set> read(count, Set(size, 0)), written(count, Set(size, 0)); //read before it was written
	for (int i = 0; i < count; i++) {
		blocks[i].live.assign(size, 0);
		for (int q = blocks[i].start; q < blocks[i].end; q++) {
			visit_uses(code[q], [&](int& reg) { if (!has(written[i], reg)) add(read[i], reg); });
			visit_results(code[q], [&](int& reg) { add(written[i], reg); });
		}
	}

	for (bool changed = true; changed;) {
		changed = false;
		for (int i = count - 1; i >= 0; i--) {
			auto& live = blocks[i].live;
			for (int next : blocks[i].next) {
				for (int q = 0; q < size; q++) {
					uint64_t all = live[q] | read[next][q] | (blocks[next].live[q] & ~written[next][q]);
					changed |= all != live[q];
					live[q] = all;
				}
			}
		}
	}
	for (int i = 0; i < count; i++) {
		blocks[i].live_before = read[i];
		for (int q = 0; q < size; q++) blocks[i].live_before[q] |= blocks[i].live[q] & ~written[i][q];
	}
}

//Returns true when something changed
bool BytecodeOptimizer::clean_jumps() {
	bool changed = false;
	while (true) {
		int count = (int)code.size();
		bool again = false;
		for (int i = 0; i < count; i++) {
			auto& it = code[i];
			if (!is_jump(it)) continue;
			for (int steps = 0; steps < 8 && it.imm._s64 < count; steps++) {
				auto& target = code[(size_t)it.imm._s64];
				long long place = -1;
				if (target.instruction == OP_JUMP) place = target.imm._s64;
				else if (is_jump(target) && it.instruction != OP_JUMP && target.a == it.a) //the result of the condition is already known
					place = target.instruction == it.instruction ? target.imm._s64 : it.imm._s64 + 1;
				if (place == -1 || place == it.imm._s64) break;
				skip_notes((int)it.imm._s64, (int)place);
				it.imm._s64 = place;
				changed = true;
			}
			if (it.imm._s64 == i + 1) {
				it.removed = again = true;
				if (it.instruction == OP_JUMP) it.behind = -1;
				else notes.lose(it.behind);	//the jump went over them
			}
		}
		if (again) compact();

		count = (int)code.size();
		find_blocks();
		remove_unreachable();
		compact();
		if (!again && (int)code.size() == count) return changed;
		changed = true;
	}
}

void BytecodeOptimizer::remove_unreachable() {
	vector<bool> reachable(blocks.size(), false);
	vector<int> waiting = { 0 };
	while (!waiting.empty()) {
		int index = waiting.back();
		waiting.pop_back();
		if (reachable[index]) continue;
		reachable[index] = true;
		for (int next : blocks[index].next) waiting.push_back(next);
	}
	for (size_t i = 0; i < blocks.size(); i++)
		if (!reachable[i]) for (int q = blocks[i].start; q < blocks[i].end; q++) {
			code[q].removed = true;
			code[q].before = code[q].behind = -1;
		}
}

// ---------------------------------------------------------------- values

void BytecodeOptimizer::start_block() {
	values.clear();
	known.clear();
	register_values.assign(procedure->register_count, -1);
}

int BytecodeOptimizer::new_value(int reg) {
	int old = register_values[reg];
	if (old >= 0 && values[old].home == reg) values[old].home = -1;
	Value value;
	value.home = reg;
	values.push_back(value);
	register_values[reg] = (int)values.size() - 1;
	return register_values[reg];
}

int BytecodeOptimizer::value_of(int reg) {
	if (register_values[reg] < 0) return new_value(reg);
	auto& value = values[register_values[reg]];
	if (value.home < 0) value.home = reg;
	return register_values[reg];
}

//Copy of the value. The best is register which is needed also after the block
void BytecodeOptimizer::set_value(int reg, int value, const Block& block) {
	int old = register_values[reg];
	if (old >= 0 && old != value && values[old].home == reg) values[old].home = -1;
	register_values[reg] = value;
	int home = values[value].home;
	if (home < 0 || (!has(block.live, home) && has(block.live, reg))) values[value].home = reg;
}

void BytecodeOptimizer::set_number(Instruction& it, long long number) {
	it.instruction = OP_CONST;
	it.a = -1;
	it.b = CONSTANT_NUMBER;
	it.imm._s64 = number;
}

static long long fit_to_kind(ValueKind kind, unsigned long long value) {
	int unused_bits = 64 - kind_size(kind) * 8;
	if (is_signed_kind(kind)) return (long long)(value << unused_bits) >> unused_bits;
	return (long long)(value << unused_bits >> unused_bits);
}

bool BytecodeOptimizer::compute(int operation, ValueKind kind, long long a, long long b, long long* result) {
	unsigned long long x = a, y = b;
	bool is_signed = is_signed_kind(kind);
	switch (operation) {
	case TYPED_ADD:			*result = fit_to_kind(kind, x + y); return true;
	case TYPED_SUB:			*result = fit_to_kind(kind, x - y); return true;
	case TYPED_MUL:			*result = fit_to_kind(kind, x * y); return true;
	case TYPED_DIV: case TYPED_MOD: {
		if (b == 0 || b == -1) return false; //error or overflow
		bool is_div = operation == TYPED_DIV;
		if (is_signed) *result = fit_to_kind(kind, is_div ? a / b : a % b);
		else *result = fit_to_kind(kind, is_div ? x / y : x % y);
		return true;
	}
	case TYPED_BIT_AND:		*result = a & b; return true;
	case TYPED_BIT_OR:		*result = a | b; return true;
	case TYPED_BIT_XOR:		*result = a ^ b; return true;
	case TYPED_SHIFT_LEFT:	*result = fit_to_kind(kind, x << (y & 63)); return true;
	case TYPED_SHIFT_RIGHT:	*result = is_signed ? a >> (y & 63) : (long long)(x >> (y & 63)); return true;
	case TYPED_EQ:			*result = a == b; return true;
	case TYPED_NE:			*result = a != b; return true;
	case TYPED_LT:			*result = is_signed ? a < b : x < y; return true;
	case TYPED_LE:			*result = is_signed ? a <= b : x <= y; return true;
	}
	return false;
}

//Changes instruction with known numbers to simpler one
void BytecodeOptimizer::simplify(Instruction& it) {
	int type = typed(it);
	auto number = [&](int reg) { return values[value_of(reg)].is_number; };
	auto value = [&](int reg) { return values[value_of(reg)].number; };

	if (type >= 0 && !is_float_kind(kind(it))) {
		if (type <= TYPED_LE && number(it.b)) {
			long long b = value(it.b), result;
			if (number(it.a) && compute(type, kind(it), value(it.a), b, &result)) set_number(it, result);
			else if ((b == 0 && (type == TYPED_ADD || type == TYPED_SUB || type == TYPED_BIT_OR || type == TYPED_BIT_XOR || type == TYPED_SHIFT_LEFT || type == TYPED_SHIFT_RIGHT))
				|| (b == 1 && (type == TYPED_MUL || type == TYPED_DIV))) {
				it.instruction = OP_MOVE;
				it.b = -1;
			}
		}
		else if (type == TYPED_FROM_INT && number(it.a)) set_number(it, fit_to_kind(kind(it), value(it.a)));
		return;
	}
	switch (it.instruction) {
	case OP_NOT:
		if (number(it.a)) set_number(it, value(it.a) == 0);
		break;
	case OP_CHECK_INDEX: {
		if (!number(it.a) || (it.b >= 0 && !number(it.b))) break;
		long long count = it.b >= 0 ? value(it.b) : it.imm._s64;
		it.removed = value(it.a) >= 0 && value(it.a) < count;
		break;
	}
	case OP_JUMP_IF: case OP_JUMP_IF_NOT:
		if (number(it.a)) {
			if ((value(it.a) != 0) == (it.instruction == OP_JUMP_IF)) {
				it.instruction = OP_JUMP;
				it.a = -1;
				it.behind = -1;
			}
			else it.removed = true;
			break;
		}
		int opposite = values[value_of(it.a)].opposite;
		if (opposite >= 0 && values[opposite].home >= 0) {
			it.a = values[opposite].home;
			it.instruction = it.instruction == OP_JUMP_IF ? OP_JUMP_IF_NOT : OP_JUMP_IF;
		}
		break;
	}
}

//Something is written there, address -1 is unknown place
void BytecodeOptimizer::forget_memory(int address, long long offset, int size) {
	for (auto& it : known) {
		if (it.size == 0) continue;
		if (address >= 0) {
			auto& written = values[address];
			auto& read = values[it.a];
			bool is_separate = it.imm + it.size <= offset || offset + size <= it.imm;
			if (address == it.a && is_separate) continue;
			if (written.base != BASE_UNKNOWN && read.base != BASE_UNKNOWN) {
				if (written.base != read.base) continue;
				long long from = read.offset + it.imm, to = written.offset + offset;
				if (from + it.size <= to || to + size <= from) continue;
			}
		}
		it.removed = true;
	}
	known.erase(remove_if(known.begin(), known.end(), [](const Known& it) { return it.removed; }), known.end());
}

void BytecodeOptimizer::number_values(const Block& block) {
	if (!block.continues) start_block();
	for (int i = block.start; i < block.end; i++) {
		auto& it = code[i];
		visit_uses(it, [&](int& reg) { reg = values[value_of(reg)].home; });
		simplify(it);
		if (it.removed) continue;

		if (it.instruction == OP_MOVE) {
			int value = value_of(it.a);
			if (register_values[it.r] == value) it.removed = true;
			else set_value(it.r, value, block);
			continue;
		}

		int type = typed(it);
		if (type == TYPED_STORE) {
			int address = value_of(it.r), value = value_of(it.a);
			int size = kind_size(kind(it));
			forget_memory(address, it.imm._s64, size);
			bool is_whole = !values[value].is_number || values[value].number == fit_to_kind(kind(it), values[value].number);
			if (size == 8 || (kind(it) == pointer_kind && is_whole)) //smaller numbers can be cut
				known.push_back({ typed_instruction(TYPED_LOAD, kind(it)), address, -1, it.imm._s64, value, size, false });
			continue;
		}

		bool is_text = it.instruction == OP_CONST && (it.b == CONSTANT_STRING || it.b == CONSTANT_DATA);
		bool is_repeatable = (type >= 0 && type != TYPED_PRINT)
			|| (type < 0 && is_pure(it) && it.instruction != OP_CALLBACK && it.instruction != OP_NATIVE && !is_text) || it.instruction == OP_CHECK_INDEX;
		if (!is_repeatable) {
			if (it.instruction == OP_ZERO || it.instruction == OP_COPY) forget_memory(value_of(it.r), 0, (int)it.imm._s64);
			else if (it.instruction == OP_CALL || it.instruction == OP_CALL_FOREIGN || it.instruction == OP_CALL_VALUE || it.instruction == OP_ASM || it.instruction == OP_FREE) forget_memory(-1, 0, 0);
			visit_results(it, [&](int& reg) { new_value(reg); });
			continue;
		}

		//Numbers of values are compared, not registers
		bool has_a = it.instruction != OP_CONST && it.instruction != OP_LOCAL_ADDRESS && it.instruction != OP_GLOBAL_ADDRESS;
		bool has_b = (type >= 0 && type <= TYPED_LE) || it.instruction == OP_OFFSET || (it.instruction == OP_CHECK_INDEX && it.b >= 0);
		int a = has_a ? value_of(it.a) : -1;
		int b = has_b ? value_of(it.b) : it.instruction == OP_CONST ? it.b : -1;
		int found = -1;
		bool is_done = false;
		for (int q = (int)known.size() - 1; q >= 0 && q >= (int)known.size() - MAX_KNOWN; q--) {
			auto& other = known[q];
			if (other.instruction != it.instruction || other.a != a || other.b != b || other.imm != it.imm._s64) continue;
			found = other.result;
			is_done = true;
			break;
		}
		if (it.instruction == OP_CHECK_INDEX) {
			if (is_done) it.removed = true;
			else known.push_back({ it.instruction, a, b, it.imm._s64, -1, 0, false });
			continue;
		}
		if (is_done && values[found].home < 0 && values[found].is_number) set_number(it, values[found].number);
		else if (is_done && values[found].home >= 0) {
			it.instruction = OP_MOVE;
			it.a = values[found].home;
			it.b = -1;
			it.imm._s64 = 0;
			if (register_values[it.r] == found) it.removed = true;
			else set_value(it.r, found, block);
			continue;
		}

		int result = new_value(it.r);
		auto& value = values[result];
		if (it.instruction == OP_CONST && it.b == CONSTANT_NUMBER) {
			value.is_number = true;
			value.number = it.imm._s64;
		}
		if (it.instruction == OP_NOT) value.opposite = a;
		if (it.instruction == OP_LOCAL_ADDRESS || it.instruction == OP_GLOBAL_ADDRESS) {
			value.base = it.instruction == OP_LOCAL_ADDRESS ? BASE_LOCAL : BASE_GLOBAL;
			value.offset = it.imm._s64;
		}
		known.push_back({ it.instruction, a, b, it.imm._s64, result, type == TYPED_LOAD ? kind_size(kind(it)) : 0, false });
	}
}

// ---------------------------------------------------------------- useless instructions

bool BytecodeOptimizer::remove_useless() {
	find_blocks();
	find_live();
	bool changed = false;
	for (auto& block : blocks) {
		Set live = block.live;
		for (int i = block.end - 1; i >= block.start; i--) {
			auto& it = code[i];
			if (is_pure(it) && (!has(live, it.r) || (it.instruction == OP_MOVE && it.a == it.r))) {
				it.removed = changed = true;
				bool is_number = it.instruction == OP_CONST && (it.b == CONSTANT_NUMBER || it.b == CONSTANT_FLOAT || it.b == CONSTANT_DOUBLE);
				if (it.instruction != OP_MOVE) move_notes(block, i, it.r, is_number ? NOTE_NUMBER : NOTE_LOST, -1, is_number ? it.imm._s64 : 0);
				else if (it.a != it.r) move_notes(block, i, it.r, NOTE_REGISTER, it.a);
				continue;
			}
			if (it.instruction == OP_MOVE && !has(live, it.a) && join_original(block, i, block.start)) {
				it.removed = changed = true;
				continue;
			}
			visit_results(it, [&](int& reg) { remove(live, reg); });
			visit_uses(it, [&](int& reg) { add(live, reg); });
		}
	}
	if (changed) compact();
	return changed;
}

// t = a + b; x = t;   ->   x = a + b;
bool BytecodeOptimizer::join_original(const Block& block, int move, int first) {
	int from = code[move].a, to = code[move].r;
	for (int i = move - 1; i >= first && i >= move - MAX_DISTANCE; i--) {
		auto& it = code[i];
		if (it.removed) continue;
		int count = 0;
		bool is_result = false, is_used = false;
		visit_results(it, [&](int& reg) {
			count++;
			is_result |= reg == from;
			is_used |= reg == to;
		});
		if (is_result) {
			if (count != 1) return false;
			it.r = to;
			if (program.follows_variables) {
				for (int q = i; q < move; q++) {
					for (int row : { q > i ? code[q].before : -1, code[q].behind }) {
						notes.replace(row, to, { -1, NOTE_LOST });
						notes.replace(row, from, { -1, NOTE_REGISTER, 0, 0, to });
					}
				}
				notes.replace(code[move].before, to, { -1, NOTE_LOST });
				notes.replace(code[move].before, from, { -1, NOTE_REGISTER, 0, 0, to });
				move_notes(block, move, from, NOTE_REGISTER, to);
			}
			return true;
		}
		visit_uses(it, [&](int& reg) { is_used |= reg == from || reg == to; });
		if (is_used) return false;
	}
	return false;
}

// ---------------------------------------------------------------- variables in memory

int BytecodeOptimizer::variable_at(long long start) {
	for (size_t i = 0; i < variables.size(); i++) if (variables[i].start == start) return (int)i;
	Variable variable;
	variable.start = start;
	variables.push_back(variable);
	return (int)variables.size() - 1;
}

//Every place must have only one kind, other variable can be there in other part of the procedure
void BytecodeOptimizer::add_member(Variable& variable, long long offset, ValueKind kind) {
	int size = kind_size(kind);
	for (auto& it : variable.members) {
		if (it.offset == offset && it.kind == kind) return;
		if (it.offset < offset + size && offset < it.offset + kind_size(it.kind)) variable.in_memory = true;
	}
	if (offset < 0 || (int)variable.members.size() == MAX_MEMBERS) variable.in_memory = true;
	if (!variable.in_memory) variable.members.push_back({ offset, kind, -1 });
}

//Every member must be whole in the range or whole out of it
void BytecodeOptimizer::check_range(Variable& variable, long long from, long long size) {
	for (auto& it : variable.members) {
		long long end = it.offset + kind_size(it.kind);
		if (it.offset >= from + size || end <= from) continue;
		if (it.offset < from || end > from + size) variable.in_memory = true;
	}
}

//The whole range will be copied to memory, so also places which nobody uses alone must have register
void BytecodeOptimizer::fill_range(Variable& variable, long long from, long long size) {
	long long place = from;
	int count = 0;
	while (place < from + size && !variable.in_memory) {
		long long next = from + size;
		int found = 0;
		for (auto& it : variable.members) {
			if (it.offset == place) found = kind_size(it.kind);
			if (it.offset > place) next = min(next, it.offset);
		}
		if (found == 0) {
			ValueKind kind = KIND_U64;
			while (place % kind_size(kind) != 0 || place + kind_size(kind) > next) kind = (ValueKind)(kind - 1);
			add_member(variable, place, kind);
			found = kind_size(kind);
		}
		place += found;
		if (++count > MAX_COPIED) variable.in_memory = true;
	}
}

void BytecodeOptimizer::check_copy(const Access& access, long long size) {
	auto is_free = [&](int index) { return index >= 0 && !variables[index].in_memory; };
	if (is_free(access.target)) check_range(variables[access.target], access.to, size);
	if (is_free(access.source)) check_range(variables[access.source], access.from, size);
	if (access.target >= 0 && access.target == access.source) variables[access.target].in_memory = true;

	if (is_free(access.target) && is_free(access.source)) { //both must have the same members
		auto& target = variables[access.target];
		auto& source = variables[access.source];
		for (size_t i = 0; i < source.members.size() && !target.in_memory; i++) {
			auto it = source.members[i];
			if (it.offset >= access.from && it.offset < access.from + size) add_member(target, it.offset - access.from + access.to, it.kind);
		}
		for (size_t i = 0; i < target.members.size() && !source.in_memory; i++) {
			auto it = target.members[i];
			if (it.offset >= access.to && it.offset < access.to + size) add_member(source, it.offset - access.to + access.from, it.kind);
		}
	}
	else if (is_free(access.source)) {
		auto& source = variables[access.source];
		if (source.is_accessed) fill_range(source, access.from, size);
		else source.in_memory = true;
	}
	else if (is_free(access.target)) {
		bool is_used = false;
		for (auto& it : variables[access.target].members) is_used |= it.offset >= access.to && it.offset < access.to + size;
		if (!is_used) variables[access.target].in_memory = true;
	}
}

void BytecodeOptimizer::find_variables(const Block& block) {
	if (!block.continues) start_block();
	auto leave = [&](int reg) {
		auto& value = values[value_of(reg)];
		if (value.base == BASE_LOCAL) variables[variable_at(value.offset)].in_memory = true;
	};
	auto find = [&](int reg, int& variable, long long& place) {
		auto& value = values[value_of(reg)];
		if (value.base != BASE_LOCAL) return;
		variable = variable_at(value.offset);
		place = value.inside;
	};

	for (int i = block.start; i < block.end; i++) {
		auto& it = code[i];
		auto& access = accesses[i];
		int type = typed(it);
		if (it.instruction == OP_MOVE) {
			set_value(it.r, value_of(it.a), block);
			continue;
		}

		Value result;
		if (type == TYPED_LOAD || type == TYPED_STORE) {
			if (type == TYPED_LOAD) find(it.a, access.source, access.from);
			else {
				find(it.r, access.target, access.to);
				leave(it.a);
			}
			int index = max(access.source, access.target);
			if (index >= 0) {
				variables[index].is_accessed = true;
				add_member(variables[index], access.from + access.to + it.imm._s64, kind(it));
			}
		}
		else if (it.instruction == OP_ZERO) find(it.r, access.target, access.to);
		else if (it.instruction == OP_COPY) {
			find(it.r, access.target, access.to);
			find(it.a, access.source, access.from);
		}
		else if (it.instruction == OP_OFFSET && values[value_of(it.b)].is_number) {
			result = values[value_of(it.a)];
			result.inside += values[value_of(it.b)].number * it.imm._s64;
			result.is_number = false;
			result.opposite = -1;
		}
		else visit_uses(it, [&](int& reg) { leave(reg); });

		visit_results(it, [&](int& reg) {
			auto& value = values[new_value(reg)];
			value.base = result.base;
			value.offset = result.offset;
			value.inside = result.inside;
			if (it.instruction == OP_CONST && it.b == CONSTANT_NUMBER) {
				value.is_number = true;
				value.number = it.imm._s64;
			}
			if (it.instruction == OP_LOCAL_ADDRESS) {
				value.base = BASE_LOCAL;
				value.offset = it.imm._s64;
			}
		});
	}

	//Address needed in other blocks isn't followed
	int next_block = (int)(&block - blocks.data()) + 1;
	for (int next : block.next) {
		if (next == next_block && blocks[next].continues) continue;
		for (int reg = 0; reg < procedure->register_count; reg++)
			if (register_values[reg] >= 0 && has(blocks[next].live_before, reg)) leave(reg);
	}
}

int BytecodeOptimizer::member_count() {
	int count = 0;
	for (auto& it : variables) count += (int)it.members.size() + (it.in_memory ? 1000 : 0);
	return count;
}

void BytecodeOptimizer::find_variables() {
	variables.clear();
	accesses.assign(code.size(), Access());
	find_blocks();
	find_live();
	for (auto& block : blocks) find_variables(block);

	//Copy between two variables changes both of them, so it must be repeated
	for (int before = -1; before != member_count();) {
		before = member_count();
		for (size_t i = 0; i < code.size(); i++) {
			auto& access = accesses[i];
			if (code[i].instruction == OP_ZERO && access.target >= 0) check_range(variables[access.target], access.to, code[i].imm._s64);
			if (code[i].instruction == OP_COPY && (access.target >= 0 || access.source >= 0)) check_copy(access, code[i].imm._s64);
		}
	}
}

//p.x = 5;   doesn't need memory when address of p isn't used for anything else. Returns true when something changed
bool BytecodeOptimizer::move_to_registers() {
	bool has_memory = false;
	for (auto& it : code) has_memory |= it.instruction == OP_LOCAL_ADDRESS;
	if (!has_memory) return false;

	find_variables();
	for (auto& variable : variables)
		if (!variable.in_memory) for (auto& it : variable.members) it.reg = procedure->register_count++;
	if (program.follows_variables) add_member_notes();

	bool changed = false;
	for (int i = 0; i < (int)code.size(); i++) {
		auto& it = code[i];
		auto& access = accesses[i];
		int type = typed(it);
		auto target = access.target >= 0 && !variables[access.target].in_memory ? &variables[access.target] : NULL;
		auto source = access.source >= 0 && !variables[access.source].in_memory ? &variables[access.source] : NULL;
		if (target == NULL && source == NULL) continue;
		changed = true;
		auto register_at = [](Variable* variable, long long offset) {
			for (auto& it : variable->members) if (it.offset == offset) return it.reg;
			return -1;
		};

		if (type == TYPED_LOAD || type == TYPED_STORE) {
			if (type == TYPED_LOAD) it.a = register_at(source, access.from + it.imm._s64);
			else it.r = register_at(target, access.to + it.imm._s64);
			it.instruction = OP_MOVE;
			it.b = -1;
			it.imm._s64 = 0;
			continue;
		}
		it.removed = true; //zero or copy
		long long size = it.imm._s64;
		long long start = target != NULL ? access.to : access.from;
		for (auto& member : (target != NULL ? target : source)->members) {
			long long offset = member.offset - start;
			if (offset < 0 || offset >= size) continue;
			if (it.instruction == OP_ZERO) add_before(i, OP_CONST, member.reg, -1, CONSTANT_NUMBER, 0);
			else if (target == NULL) add_before(i, typed_instruction(TYPED_STORE, member.kind), it.r, member.reg, -1, offset);
			else if (source == NULL) add_before(i, typed_instruction(TYPED_LOAD, member.kind), member.reg, it.a, -1, offset);
			else add_before(i, OP_MOVE, member.reg, register_at(source, offset + access.from), -1, 0);
		}
	}
	if (changed) compact();
	return changed;
}

// ---------------------------------------------------------------- loops

//From the outer ones, all have only one entry
vector<BytecodeOptimizer::Loop> BytecodeOptimizer::find_loops() {
	map<int, int> ends;
	for (int i = 0; i < (int)code.size(); i++)
		if (is_jump(code[i]) && code[i].imm._s64 <= i) ends[(int)code[i].imm._s64] = i;
	vector<Loop> loops;
	for (auto& it : ends) {
		bool is_right = true;
		for (int i = 0; i < (int)code.size(); i++) {
			bool is_inside = i >= it.first && i <= it.second;
			if (!is_inside && is_jump(code[i]) && code[i].imm._s64 > it.first && code[i].imm._s64 <= it.second) is_right = false;
		}
		if (is_right) loops.push_back({ it.first, it.second });
	}
	return loops;
}

//Constant in loop is set only once before it. Numbers in exe are directly in the instructions, so only floats are moved there
void BytecodeOptimizer::move_constants() {
	auto loops = find_loops();
	bool changed = false;
	for (int i = 0; i < (int)code.size(); i++) {
		auto& it = code[i];
		bool is_float = it.instruction == OP_CONST && (it.b == CONSTANT_FLOAT || it.b == CONSTANT_DOUBLE);
		bool is_moved = is_exe ? is_float : it.instruction == OP_CONST || it.instruction == OP_LOCAL_ADDRESS || it.instruction == OP_GLOBAL_ADDRESS;
		if (!is_moved) continue;
		for (auto& loop : loops) {
			if (i < loop.start || i > loop.end) continue;
			int reg = -1;
			for (auto& other : loop.constants)
				if (other.instruction == it.instruction && other.b == it.b && other.imm._s64 == it.imm._s64) reg = other.r;
			if (reg < 0) {
				reg = procedure->register_count++;
				loop.constants.push_back(it);
				loop.constants.back().r = reg;
				add_before(loop.start, it.instruction, reg, -1, it.b, it.imm._s64);
				loop_ends[loop.start] = loop.end;
			}
			it.instruction = OP_MOVE;
			it.a = reg;
			it.b = -1;
			it.imm._s64 = 0;
			changed = true;
			break;
		}
	}
	if (changed) clean_loops();
}

void BytecodeOptimizer::clean_loops() {
	compact();
	find_blocks();
	find_live();
	for (auto& block : blocks) number_values(block);
	compact();
	while (remove_useless());
}

//Instruction of the block which set the register, -1 when it was before the block
int BytecodeOptimizer::find_change(int reg, int first, int place) {
	for (int i = place - 1; i >= first; i--) {
		bool is_found = false;
		visit_results(code[i], [&](int& other) { is_found |= other == reg; });
		if (is_found) return i;
	}
	return -1;
}

//Its values are the same all the time and it can't end with error
bool BytecodeOptimizer::can_leave_loop(const Loop& loop, const vector<bool>& changed, int first, int place, int depth) {
	auto& it = code[place];
	if (!is_pure(it) || depth > MAX_DEPTH) return false;
	if (it.instruction == OP_CONST) return it.b == CONSTANT_NUMBER || it.b == CONSTANT_FLOAT || it.b == CONSTANT_DOUBLE;
	if (typed(it) < 0 && it.instruction != OP_MOVE && it.instruction != OP_OFFSET && it.instruction != OP_U64_TO_F32 && it.instruction != OP_U64_TO_F64) return false;
	bool result = true;
	visit_uses(it, [&](int& reg) {
		if (!result || reg >= (int)changed.size() || !changed[reg]) return; //new registers are set before the loop
		int from = find_change(reg, first, place);
		result = from >= 0 && can_leave_loop(loop, changed, first, from, depth + 1);
	});
	return result;
}

//Returns new register with the value
int BytecodeOptimizer::move_from_loop(const Loop& loop, const vector<bool>& changed, int first, int place) {
	ByteCode moved = code[place];
	visit_uses(moved, [&](int& reg) {
		if (reg < (int)changed.size() && changed[reg]) reg = move_from_loop(loop, changed, first, find_change(reg, first, place));
	});
	if (moved.instruction == OP_MOVE) return moved.a;
	int result = procedure->register_count++;
	add_before(loop.start, moved.instruction, result, moved.a, moved.b, moved.imm._s64);
	return result;
}

// for ... { x[i * N + k] ... }   ->   t = i * N; for ... { x[t + k] ... }
void BytecodeOptimizer::move_computations() {
	bool has_moved = false;
	auto loops = find_loops();
	if (loops.empty()) return;
	find_blocks();
	for (auto& loop : loops) {
		vector<bool> changed(procedure->register_count, false);
		for (int i = loop.start; i <= loop.end; i++) visit_results(code[i], [&](int& reg) { changed[reg] = true; });
		int count = 0;
		for (auto& block : blocks) {
			if (block.start < loop.start || block.start > loop.end) continue;
			for (int i = block.start; i < block.end && count < MAX_MOVED; i++) {
				auto& it = code[i];
				int type = typed(it);
				bool is_float = type >= 0 && is_float_kind(kind(it));
				bool is_long = type == TYPED_MUL || (is_float && type <= TYPED_DIV) || (is_float && type == TYPED_FROM_INT) || type == TYPED_FROM_F32 || type == TYPED_FROM_F64
					|| it.instruction == OP_U64_TO_F32 || it.instruction == OP_U64_TO_F64;
				if (!is_long || !can_leave_loop(loop, changed, block.start, i, 0)) continue;
				it.a = move_from_loop(loop, changed, block.start, i);
				it.instruction = OP_MOVE;
				it.b = -1;
				it.imm._s64 = 0;
				loop_ends[loop.start] = loop.end;
				count++;
				has_moved = true;
			}
		}
	}
	if (has_moved) clean_loops();
}

//Condition is copied to the end of the loop, so there is only one jump in every step. The first one stays before the loop
void BytecodeOptimizer::turn_loops() {
	if (is_web) return; //it has own loops
	map<int, int> conditions;	//jump on it by the jump at the end
	for (int i = 0; i < (int)code.size(); i++) {
		if (code[i].instruction != OP_JUMP || code[i].imm._s64 >= i) continue;
		int start = (int)code[i].imm._s64, place = start;
		while (place < i && place < start + MAX_CONDITION && !is_jump(code[place]) && !(code[place].instruction >= OP_CALL && code[place].instruction <= OP_NO_RETURN)) place++;
		if (place < i && (code[place].instruction == OP_JUMP_IF || code[place].instruction == OP_JUMP_IF_NOT) && code[place].imm._s64 == i + 1) conditions[i] = place;
	}
	if (conditions.empty()) return;

	vector<Instruction> changed;
	vector<int> places;
	for (int i = 0; i < (int)code.size(); i++) {
		places.push_back((int)changed.size());
		auto found = conditions.find(i);
		if (found == conditions.end()) {
			changed.push_back(code[i]);
			continue;
		}
		for (int q = (int)code[i].imm._s64; q <= found->second; q++) {
			changed.push_back(code[q]);
			changed.back().origin = code[i].origin;
		}
		auto& first = changed[places.back()];
		first.before = notes.join(code[i].before, first.before);
		auto& last = changed.back();
		last.instruction = last.instruction == OP_JUMP_IF ? OP_JUMP_IF_NOT : OP_JUMP_IF;
		last.imm._s64 = found->second + 1;
	}
	places.push_back((int)changed.size());
	for (auto& it : changed) if (is_jump(it)) it.imm._s64 = places[(size_t)it.imm._s64];
	code = move(changed);
}

// ---------------------------------------------------------------- texts

//Finds all joins in the block, how many times is every value used and which instructions can be between two joins
void BytecodeOptimizer::find_joins(const Block& block, vector<Join>& joins, vector<int>& uses, vector<bool>& harmless) {
	start_block();
	struct Store { int place, value; long long offset; };
	vector<Store> stores;	//to memory of the procedure, only values of texts
	auto use = [&](int value) {
		if (value >= (int)uses.size()) uses.resize(value + 1, 0);
		uses[value]++;
	};

	for (int i = block.start; i < block.end; i++) {
		auto& it = code[i];
		int type = typed(it);
		if (it.instruction == OP_MOVE) {
			set_value(it.r, value_of(it.a), block);
			harmless.push_back(true);
			continue;
		}
		visit_uses(it, [&](int& reg) { use(value_of(reg)); });
		harmless.push_back(is_pure(it) || type == TYPED_LOAD || it.instruction == OP_CHECK_INDEX);

		if (type == TYPED_STORE && kind(it) == pointer_kind) {
			auto& address = values[value_of(it.r)];
			if (address.base == BASE_LOCAL) stores.push_back({ i, value_of(it.a), address.offset + it.imm._s64 });
		}

		Join join;
		if (it.instruction == OP_CALL) {
			harmless.back() = program.text_procedures.count((int)it.imm._s64) != 0;
			if (it.imm._s64 == program.concat_procedure && it.b == 2) join.parts = { value_of(it.a), value_of(it.a + 1) };
			if (program.text_joins.count(procedure->address + it.origin)) {
				auto list = values[value_of(it.a)];
				auto count = values[value_of(it.a + 1)];
				bool is_known = list.base == BASE_LOCAL && count.is_number;
				for (long long q = 0; is_known && q < count.number; q++) {
					int s = (int)stores.size() - 1;
					while (s >= 0 && stores[s].offset != list.offset + q * pointer_size) s--;
					is_known = s >= 0;
					if (!is_known) break;
					join.parts.push_back(stores[s].value);
					join.stores.push_back(stores[s].place);
				}
				if (!is_known) join.parts.clear();
			}
		}
		visit_results(it, [&](int& reg) {
			int value = new_value(reg);
			if (it.instruction == OP_CONST && it.b == CONSTANT_NUMBER) {
				values[value].is_number = true;
				values[value].number = it.imm._s64;
			}
			if (it.instruction == OP_LOCAL_ADDRESS) {
				values[value].base = BASE_LOCAL;
				values[value].offset = it.imm._s64;
			}
		});
		if (!join.parts.empty()) {
			join.place = i;
			join.result = register_values[it.r];
			joins.push_back(join);
			for (int place : join.stores) { //the list is only for this call
				harmless[place - block.start] = true;
				stores.erase(find_if(stores.begin(), stores.end(), [&](const Store& it) { return it.place == place; }));
			}
		}
	}
	for (int reg = 0; reg < procedure->register_count; reg++) if (has(block.live, reg) && register_values[reg] >= 0) use(register_values[reg]);
	uses.resize(values.size(), 0);
}

// a = x + y; a = a + z;   ->   a = join(x, y, z);   the text between them would be only copied and nobody else sees it
bool BytecodeOptimizer::join_texts(const Block& block) {
	if (program.join_procedure < 0) return false;
	int count = 0;
	for (int i = block.start; i < block.end; i++)
		if (code[i].instruction == OP_CALL && (program.text_joins.count(procedure->address + code[i].origin) || code[i].imm._s64 == program.concat_procedure)) count++;
	if (count < 2) return false;

	vector<Join> joins;
	vector<int> uses;
	vector<bool> harmless;
	find_joins(block, joins, uses, harmless);

	for (int i = 0; i + 1 < (int)joins.size(); i++) {
		if (uses[joins[i].result] != 1) continue;
		for (int q = i + 1; q < (int)joins.size() && joins[i].next < 0; q++) {
			auto& parts = joins[q].parts;
			auto found = find(parts.begin(), parts.end(), joins[i].result);
			if (found == parts.end() || joins[q].is_used) continue;
			bool can_wait = true;
			for (int place = joins[i].place + 1; place < joins[q].place; place++) can_wait &= harmless[place - block.start];
			if (!can_wait) break;
			joins[i].next = q;
			joins[q].is_used = true;
			joins[q].part = (int)(found - parts.begin());
		}
	}

	bool changed = false;
	for (int last = 0; last < (int)joins.size(); last++) {
		if (!joins[last].is_used || joins[last].next >= 0) continue;
		vector<int> chain; //from the last one
		for (int i = last; i >= 0;) {
			chain.push_back(i);
			int previous = -1;
			for (int q = 0; q < i; q++) if (joins[q].next == i) previous = q;
			i = previous;
		}
		int total = 1;
		for (int i : chain) total += (int)joins[i].parts.size() - 1;

		int list = procedure->register_count;		//address, then two arguments of the call
		procedure->register_count += 3;
		int memory = procedure->memory_size;
		procedure->memory_size += (total * pointer_size + 7) & ~7;

		int start = 0, size = total, first = INT_MAX;
		for (int i : chain) {
			auto& join = joins[i];
			auto& call = code[join.place];
			int own = (int)join.parts.size();
			int inside = size - own + 1;			//how many parts has the previous join
			for (int q = 0; q < own; q++) {
				int position = start + (join.part >= 0 && q > join.part ? q + inside - 1 : q);
				if (q == join.part) {
					if (!join.stores.empty()) code[join.stores[q]].removed = true;
					continue;
				}
				if (join.stores.empty()) add_before(join.place, typed_instruction(TYPED_STORE, pointer_kind), list, call.a + q, -1, position * pointer_size);
				else {
					auto& old = code[join.stores[q]];
					old.r = list;
					old.imm._s64 = position * pointer_size;
					first = min(first, join.stores[q]);
				}
			}
			first = min(first, join.place);
			if (i == last) {
				add_before(join.place, OP_MOVE, list + 1, list, -1, 0);
				add_before(join.place, OP_CONST, list + 2, -1, CONSTANT_NUMBER, total);
				call.a = list + 1;
				call.imm._s64 = program.join_procedure;
				program.text_joins.insert(procedure->address + call.origin);
			}
			else {
				call.removed = true;
				move_notes(block, join.place, call.r);
			}
			start += max(join.part, 0);
			size = inside;
		}
		ByteCode address = { OP_LOCAL_ADDRESS, list, -1, -1 };
		address.imm._s64 = memory;
		added[first].insert(added[first].begin(), address);
		changed = true;
	}
	return changed;
}
