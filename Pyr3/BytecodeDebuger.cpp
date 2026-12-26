#include "BytecodeDebuger.h"
#include "Utils.h"

static const char* kind_names[] = { "s8", "s16", "s32", "s64", "u8", "u16", "u32", "u64", "float", "f64" };

static void print(const char* name, const string& text = "") {
	printf("%12s ", name);
	fwrite(text.data(), 1, text.size(), stdout); //text in the program can contain zero
}

//Register with name of variable which is there: v1(count)
string BytecodeDebuger::reg(int index) {
	for (auto it = procedure->variables.rbegin(); it != procedure->variables.rend(); it++) {
		if (it->in_register && it->index == index && position >= it->from && position < it->to)
			return "v" + to_string(index) + "(" + it->name->value + ")";
	}
	return "v" + to_string(index);
}

string BytecodeDebuger::regs(int first, int count) {
	string text;
	for (int i = 0; i < count; i++) text += (i > 0 ? ", " : "") + reg(first + i);
	return text;
}

string BytecodeDebuger::memory(int address, long long offset) {
	return "[" + reg(address) + (offset != 0 ? " + " + to_string(offset) : "") + "]";
}

static string name_or_offset(const char* where, const string& name, long long offset) {
	return string(where) + " + " + to_string(offset) + (name.empty() ? "" : " (" + name + ")");
}

string BytecodeDebuger::global_name(long long offset) {
	for (auto& it : program.globals) if (it.index == offset) return it.name->value;
	return "";
}

//add:14, procedures from runtime aren't printed
string BytecodeDebuger::place_of(const ProcedureCode& called) {
	return called.is_runtime ? "runtime." + called.name : called.name + ":" + to_string(numbers[called.address]);
}

string BytecodeDebuger::local_name(long long offset) {
	for (auto& it : procedure->variables)
		if (!it.in_register && it.index == offset && position >= it.from && position < it.to) return it.name->value;
	return "";
}

string BytecodeDebuger::source_line(Token* token) {
	auto found = sources.find(token->file_name);
	if (found == sources.end()) {
		found = sources.insert({ token->file_name, {} }).first;
		string code;
		Utils::load_file(fs::u8path(token->file_name), code);
		stringstream stream(code);
		string line;
		while (getline(stream, line)) found->second.push_back(line);
	}

	if (token->row < 1 || token->row > (int)found->second.size()) return "";
	string line = found->second[token->row - 1];
	size_t first = line.find_first_not_of(" \t");
	size_t last = line.find_last_not_of(" \t\r");
	return first == string::npos ? "" : line.substr(first, last - first + 1);
}

string BytecodeDebuger::constant(const ByteCode& bc) {
	if (bc.b == CONSTANT_FLOAT) {
		char buffer[32];
		snprintf(buffer, sizeof(buffer), "%.7g", bc.imm._float);
		return buffer;
	}
	if (bc.b == CONSTANT_DOUBLE) {
		char buffer[32];
		snprintf(buffer, sizeof(buffer), "%.15g", bc.imm._double);
		return buffer;
	}
	if (bc.b == CONSTANT_STRING) {
		auto value = (const StringValue*)to_address(bc.imm);
		return Utils::quote(value->data, (size_t)value->count, 40);
	}
	if (bc.b == CONSTANT_DATA) return "data, " + to_string(program.find_block(to_address(bc.imm))->bytes.size()) + " bytes";
	return to_string(bc.imm._s64);
}

void BytecodeDebuger::print_typed(const ByteCode& bc) {
	int index = bc.instruction - OP_ADD_S8;
	int kind = index / TYPED_COUNT;
	const char* operation = NULL;

	switch (index % TYPED_COUNT) {
	case TYPED_ADD:		operation = "+"; break;
	case TYPED_SUB:		operation = "-"; break;
	case TYPED_MUL:		operation = "*"; break;
	case TYPED_DIV:		operation = "/"; break;
	case TYPED_MOD:		operation = "%"; break;
	case TYPED_BIT_AND:	operation = "&"; break;
	case TYPED_BIT_OR:	operation = "|"; break;
	case TYPED_BIT_XOR:	operation = "^"; break;
	case TYPED_SHIFT_LEFT:	operation = "<<"; break;
	case TYPED_SHIFT_RIGHT:	operation = ">>"; break;
	case TYPED_EQ:		operation = "=="; break;
	case TYPED_NE:		operation = "!="; break;
	case TYPED_LT:		operation = "<"; break;
	case TYPED_LE:		operation = "<="; break;
	case TYPED_LOAD:	print("mov", reg(bc.r) + ", " + memory(bc.a, bc.imm._s64)); break;
	case TYPED_STORE:	print("mov", memory(bc.r, bc.imm._s64) + ", " + reg(bc.a)); break;
	case TYPED_FROM_INT: print("cast", reg(bc.a) + " -> " + reg(bc.r)); break;
	case TYPED_FROM_F32: print("cast", reg(bc.a) + " float -> " + reg(bc.r)); break;
	case TYPED_FROM_F64: print("cast", reg(bc.a) + " f64 -> " + reg(bc.r)); break;
	case TYPED_PRINT:	print("print", reg(bc.a)); break;
	}
	if (operation != NULL) print("binop", reg(bc.r) + ", " + reg(bc.a) + " " + operation + " " + reg(bc.b));
	if (kind != KIND_S64) printf(" %s", kind_names[kind]);
}

void BytecodeDebuger::print_instruction(const ByteCode& bc) {
	long long imm = bc.imm._s64;
	string jump = bc.instruction == OP_JUMP || bc.instruction == OP_JUMP_IF || bc.instruction == OP_JUMP_IF_NOT ? to_string(numbers[(size_t)imm]) : "";

	switch (bc.instruction) {
	case OP_CONST:
		if (bc.b == CONSTANT_TYPE) print("emit_type", string(((const StringValue*)to_address(bc.imm))->data) + " -> " + reg(bc.r));
		else print("constant", reg(bc.r) + " = " + constant(bc));
		break;
	case OP_MOVE:			print("mov", reg(bc.r) + ", " + reg(bc.a)); break;
	case OP_NOT:			print("binop", reg(bc.r) + ", !" + reg(bc.a)); break;
	case OP_STRING_EQ:		print("binop", reg(bc.r) + ", " + reg(bc.a) + " == " + reg(bc.b) + " string"); break;
	case OP_U64_TO_F32:		print("cast", reg(bc.a) + " u64 -> " + reg(bc.r) + " float"); break;
	case OP_U64_TO_F64:		print("cast", reg(bc.a) + " u64 -> " + reg(bc.r) + " f64"); break;
	case OP_STRING_FROM_C:	print("cast", reg(bc.a) + " *char -> " + reg(bc.r) + " string"); break;
	case OP_LOCAL_ADDRESS:	print("address", reg(bc.r) + " = " + name_or_offset("memory", local_name(imm), imm)); break;
	case OP_GLOBAL_ADDRESS:	print("address", reg(bc.r) + " = " + name_or_offset("global", global_name(imm), imm)); break;
	case OP_OFFSET:			print("address", reg(bc.r) + " = " + reg(bc.a) + " + " + reg(bc.b) + " * " + to_string(imm)); break;
	case OP_ZERO:			print("zero", memory(bc.r, 0) + ", " + to_string(imm) + " bytes"); break;
	case OP_COPY:			print("copy", memory(bc.r, 0) + ", " + memory(bc.a, 0) + ", " + to_string(imm) + " bytes"); break;
	case OP_JUMP:			print("jump", jump); break;
	case OP_JUMP_IF:		print("jump_if", reg(bc.a) + " == 1, " + jump); break;
	case OP_JUMP_IF_NOT:	print("jump_if", reg(bc.a) + " != 1, " + jump); break;
	case OP_CALL: {
		auto& called = program.procedures[(size_t)imm];
		int results = (int)types->return_types(called.procedure).size();
		print("call", place_of(called) + "(" + regs(bc.a, bc.b) + ")");
		if (results > 0) printf(" -> %s", regs(bc.r, results).c_str());
		break;
	}
	case OP_CALL_VALUE:
		print("call", reg(bc.a + bc.b - 1) + "(" + regs(bc.a, bc.b - 1) + ")");
		if (imm > 0) printf(" -> %s", regs(bc.r, (int)imm).c_str());
		break;
	case OP_CALL_FOREIGN: {
		auto& called = program.foreigns[(size_t)imm];
		print("call_dll", called.library + ":" + called.name + "(" + regs(bc.a, bc.b) + ") -> " + reg(bc.r));
		break;
	}
	case OP_ASM:
		print("asm", regs(bc.a, bc.b));
		if (program.asms[(size_t)imm].result_count > 0) printf(" -> %s", regs(bc.r, program.asms[(size_t)imm].result_count).c_str());
		break;
	case OP_CALLBACK: {
		auto& called = program.procedures[(size_t)imm];
		print(bc.b == CALLBACK_VALUE ? "address" : "c_call", place_of(called) + " -> " + reg(bc.r));
		break;
	}
	case OP_RETURN:			print("return", regs(bc.a, bc.b)); break;
	case OP_NO_RETURN:		print("no_return"); break;
	case OP_MEMORY:			print("memory"); break;
	case OP_MALLOC:			print("malloc", reg(bc.r) + " >> " + reg(bc.a)); break;
	case OP_CATCH_TEXT:		print("text", reg(bc.r) + " >> " + reg(bc.a)); break;
	case OP_FREE:			print("free", reg(bc.a)); break;
	case OP_CHECK_INDEX:	print("check", reg(bc.a) + " < " + (bc.b >= 0 ? reg(bc.b) : to_string(imm))); break;
	case OP_FAIL:			print("fail", reg(bc.a)); break;
	case OP_PRINT_BOOL:		print("print", reg(bc.a) + " bool"); break;
	case OP_PRINT_CHAR:		print("print", reg(bc.a) + " char"); break;
	case OP_PRINT_STRING:	print("print", reg(bc.a) + " string"); break;
	case OP_PRINT_POINTER:	print("print", reg(bc.a) + " ptr"); break;
	case OP_PRINT_TYPE:		print("print", reg(bc.a) + " type"); break;
	case OP_NATIVE:			print("native", to_string(imm) + " -> " + reg(bc.r)); break;
	default:				print_typed(bc); break;
	}
}

void BytecodeDebuger::debug() {
	string last_line;

	//Runtime is the same in every program, so it's skipped
	auto is_hidden = [&](const ByteCode& bc) { return bc.token != NULL && program.runtime_files.count(bc.token->file_name) != 0; };
	int number = 1;
	for (auto& it : program.code) {
		numbers.push_back(number);
		if (!is_hidden(it)) number++;
	}

	for (position = 0; position < (int)program.code.size(); position++) {
		for (auto& it : program.procedures) {
			if (it.address != position || it.is_runtime) continue;
			procedure = &it;
			last_line = "";
			printf("\n         //Procedure %s\n", it.name.c_str());
		}

		auto& bc = program.code[position];
		if (is_hidden(bc)) continue;
		printf("%7d: ", numbers[position]);
		print_instruction(bc);

		//source code is only at the first instruction from the line
		if (bc.token != NULL) {
			string line = string(bc.token->file_name) + ":" + to_string(bc.token->row);
			if (line != last_line && !source_line(bc.token).empty()) printf("\t//%d: %s", bc.token->row, source_line(bc.token).c_str());
			last_line = line;
		}
		printf("\n");
	}
	printf("\n");
}
