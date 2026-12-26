#include "Arm64Encoder.h"

//name, form, opcode, opcode with number or kind of reading. The same text is in compiler/arm64_asm.pyr
static const char* RULES =
	"add three 8B000000 91000000|sub three CB000000 D1000000|and three 8A000000|orr three AA000000|eor three CA000000|"
	"mul three 9B007C00|sdiv three 9AC00C00|udiv three 9AC00800|smulh wide 9B407C00|umulh wide 9BC07C00|"
	"lsl shift 9AC02000|lsr shift 9AC02400|asr shift 9AC02800|cmp compare EB00001F F100001F|mov mov|adr address|"
	"ldr memory 0 1|str memory 0 0|ldrb memory 1 1|strb memory 1 0|ldrh memory 2 1|strh memory 2 0|"
	"ldrsb memory 1 2|ldrsh memory 2 2|ldrsw memory 4 2|"
	"ldar ordered C8DFFC00|stlr ordered C89FFC00|ldxr ordered C85F7C00|ldaxr ordered C85FFC00|stxr exclusive C8007C00|stlxr exclusive C800FC00|"
	"fadd floats 1E602800|fsub floats 1E603800|fmul floats 1E600800|fdiv floats 1E601800|"
	"fsqrt float 1E61C000|fneg float 1E614000|fabs float 1E60C000|fmov float 1E604000|"
	"b jump 14000000|blr call D63F0000|dc cache D50B7B20|ic cache D50B7520|cbz zero B4000000|cbnz zero B5000000|"
	"nop plain D503201F|yield plain D503203F|dmb plain D5033BBF|dsb plain D5033B9F|isb plain D5033FDF|svc number D4000001|brk number D4200000|";

static const char* CONDITIONS[] = { "eq", "ne", "hs", "lo", "mi", "pl", "vs", "vc", "hi", "ls", "ge", "lt", "gt", "le" };

const map<string, Arm64Encoder::Rule>& Arm64Encoder::rules() {
	static map<string, Rule> all;
	if (!all.empty()) return all;
	stringstream list(RULES);
	string line;
	while (getline(list, line, '|')) {
		stringstream words(line);
		string name;
		Rule rule;
		words >> name >> rule.form >> hex >> rule.opcode >> rule.other;
		all[name] = rule;
	}
	for (int i = 0; i < 14; i++) {
		Rule rule;
		rule.form = "jump";
		rule.opcode = 0x54000000 | i;
		all[string("b") + CONDITIONS[i]] = rule;
	}
	return all;
}

//x18 and from x27 to x30 belong to the system and to the compiler, so they aren't here
bool Arm64Encoder::find_register(const string& name, AsmOperand& operand) {
	auto found = [&](int kind, int reg, int size) {
		operand.kind = kind;
		operand.reg = reg;
		operand.size = size;
		return true;
	};
	if (name == "sp") return found(ASM_REGISTER, Arm64Assembler::STACK, 8);
	if (name == "xzr") return found(ASM_REGISTER, Arm64Assembler::ZERO, 8);
	if (name == "wzr") return found(ASM_REGISTER, Arm64Assembler::ZERO, 4);
	for (int i = 0; i <= 26; i++) {
		string number = to_string(i);
		if (i != 18 && name == "x" + number) return found(ASM_REGISTER, i, 8);
		if (i != 18 && name == "w" + number) return found(ASM_REGISTER, i, 4);
		if (i < 8 && name == "d" + number) return found(ASM_FLOAT_REGISTER, i, 8);
		if (i < 8 && name == "s" + number) return found(ASM_FLOAT_REGISTER, i, 4);
	}
	return false;
}

bool Arm64Encoder::is_label(const string& instruction, size_t operand) {
	if (instruction == "dc" || instruction == "ic") return operand == 0; //it's name of the operation
	return (instruction[0] == 'b' && instruction != "blr") || ((instruction == "cbz" || instruction == "cbnz") && operand == 1);
}

AsmCode Arm64Encoder::encode(const AST_Asm* ast) {
	for (auto& instruction : ast->code) {
		if (instruction.label.empty()) continue;
		if (labels.count(instruction.label)) interpret->fail(instruction.token, "Label '%s' is already defined", instruction.label.c_str());
		labels[instruction.label] = code.new_label();
	}
	result.written.resize(variables.size());
	for (auto& instruction : ast->code) {
		it = &instruction;
		if (!it->label.empty()) {
			code.set_label(labels[it->label]);
			continue;
		}
		result.lines.push_back({ code.position(), it->token });
		encode(it->operands);
	}
	code.finish_labels();
	result.code = image.code;
	return result;
}

static bool is_stack(const AsmOperand& operand) { return operand.kind == ASM_REGISTER && operand.reg == Arm64Assembler::STACK && operand.token->value == "sp"; }

//Names of constants are changed to numbers
void Arm64Encoder::prepare(AsmOperand& operand) {
	auto use_register = [&](int reg) {
		for (int i = 0; i <= R15; i++) if (Arm64Assembler::register_number((Reg)i) == reg) result.used_registers |= 1 << i;
	};
	if (operand.kind == ASM_VARIABLE) {
		auto& variable = variables[operand.variable];
		if (variable.is_number) {
			operand.kind = ASM_NUMBER;
			operand.number = variable.number;
		}
		else operand.size = variable.size;
	}
	if (operand.kind == ASM_MEMORY) {
		if (operand.base < 0 || operand.index >= 0 || operand.is_wrong) interpret->fail(operand.token, "Address can be only [register + number]");
		for (auto& name : operand.names) operand.number += name.second * variables[name.first].number;
		use_register(operand.base);
	}
	if (operand.kind == ASM_REGISTER) use_register(operand.reg);
}

//The instruction changes this operand
void Arm64Encoder::write(const AsmOperand& operand) {
	if (is_stack(operand)) interpret->fail(it->token, "Stack can't be changed in #asm for ARM64");
	if (operand.kind == ASM_VARIABLE) result.written[variables[operand.variable].slot] = true;
}

int Arm64Encoder::label_of(const AsmOperand& operand) {
	if (operand.kind != ASM_LABEL) wrong();
	if (!labels.count(operand.name)) interpret->fail(operand.token, "Label '%s' not found", operand.name.c_str());
	return labels[operand.name];
}

//Opcode is as for Arm64Assembler::place
void Arm64Encoder::access(unsigned opcode, int size, int reg, const AsmOperand& operand) {
	if (operand.kind == ASM_MEMORY) {
		long long offset = operand.number;
		if (offset < -256 || offset >= 4096 * size || (offset >= 256 && offset % size != 0)) interpret->fail(operand.token, "Offset %lld is too big", offset);
		code.place(opcode, size, reg, operand.base, offset);
	}
	else if (operand.kind == ASM_VARIABLE) {
		if (operand.size != size) interpret->fail(it->token, "Operands have different sizes, %d and %d bytes", size, operand.size);
		result.places.push_back({ code.position(), variables[operand.variable].slot, 0 });
		code.place(opcode, size, reg, Arm64Assembler::STACK, 0);
	}
	else wrong();
}

void Arm64Encoder::encode(vector<AsmOperand> operands) {
	auto rule = rules().find(it->prefixes.empty() ? it->name : it->prefixes[0]);
	if (rule == rules().end()) interpret->fail(it->token, "Unknown instruction '%s'", (it->prefixes.empty() ? it->name : it->prefixes[0]).c_str());
	for (auto& operand : operands) prepare(operand);
	encode_rule(rule->second, operands);
}

void Arm64Encoder::encode_rule(const Rule& rule, vector<AsmOperand>& operands) {
	auto& form = rule.form;
	size_t count = operands.size();
	auto is_register = [&](size_t i) { return i < count && operands[i].kind == ASM_REGISTER; };
	auto is_plain = [&](size_t i) { return is_register(i) && !is_stack(operands[i]); };
	auto is_float = [&](size_t i) { return i < count && operands[i].kind == ASM_FLOAT_REGISTER; };
	auto is_number = [&](size_t i) { return i < count && operands[i].kind == ASM_NUMBER; };
	auto check_sizes = [&](size_t a, size_t b) {
		if (operands[a].size != operands[b].size) interpret->fail(it->token, "Operands have different sizes, %d and %d bytes", operands[a].size, operands[b].size);
	};
	auto reg = [&](size_t i) { return (unsigned)operands[i].reg; };
	unsigned opcode = rule.opcode;

	if (form == "plain") {
		if (count != 0) wrong();
		code.instruction(opcode);
	}
	else if (form == "number") {
		if (count != 1 || !is_number(0)) wrong();
		if (operands[0].number < 0 || operands[0].number > 65535) wrong_number(operands[0]);
		code.instruction(opcode | (unsigned)operands[0].number << 5);
	}
	else if (form == "call") { //it changes the same registers as normal call
		if (count != 1 || !is_plain(0) || operands[0].size != 8) wrong();
		code.instruction(opcode | reg(0) << 5);
	}
	else if (form == "cache") { //code written to memory can run only after them
		if (count != 2 || operands[0].kind != ASM_LABEL || operands[0].name != (it->name == "dc" ? "cvau" : "ivau") || !is_plain(1) || operands[1].size != 8) wrong();
		code.instruction(opcode | reg(1));
	}
	else if (form == "jump") {
		if (count != 1) wrong();
		code.label_instruction(opcode, label_of(operands[0]));
	}
	else if (form == "zero") {
		if (count != 2 || !is_plain(0)) wrong();
		code.label_instruction((operands[0].size == 4 ? opcode ^ 1u << 31 : opcode) | reg(0), label_of(operands[1]));
	}
	else if (form == "three" || form == "wide" || form == "shift") {
		if (count != 3 || !is_register(0) || !is_register(1)) wrong();
		check_sizes(0, 1);
		write(operands[0]);
		bool is_small = operands[0].size == 4;
		if (is_small && form == "wide") wrong();
		if (is_number(2)) {
			long long number = operands[2].number;
			if (form == "shift") {
				unsigned bits = is_small ? 32 : 64;
				if (!is_plain(1)) wrong();
				if (number < 0 || number >= bits) wrong_number(operands[2]);
				unsigned size = (unsigned)number;
				unsigned base = it->name == "asr" ? 0x93400000 : 0xD3400000;
				if (is_small) base ^= 0x80400000;
				code.instruction(base | (it->name == "lsl" ? (bits - size) % bits << 16 | (bits - 1 - size) << 10 : size << 16 | (bits - 1) << 10) | reg(1) << 5 | reg(0));
				return;
			}
			if (rule.other == 0 || operands[1].token->value == "xzr" || operands[1].token->value == "wzr" || operands[0].token->value == "xzr" || operands[0].token->value == "wzr") wrong();
			if (number < 0 || number > 4095) wrong_number(operands[2]);
			code.instruction((is_small ? rule.other ^ 1u << 31 : rule.other) | (unsigned)number << 10 | reg(1) << 5 | reg(0));
			return;
		}
		if (!is_plain(1) || !is_plain(2)) wrong();
		check_sizes(1, 2);
		code.instruction((is_small ? opcode ^ 1u << 31 : opcode) | reg(2) << 16 | reg(1) << 5 | reg(0));
	}
	else if (form == "compare") {
		if (count != 2 || !is_plain(0) || !(is_plain(1) || is_number(1))) wrong();
		unsigned size = operands[0].size == 4 ? 1u << 31 : 0;
		if (is_number(1)) {
			if (operands[1].number < 0 || operands[1].number > 4095) wrong_number(operands[1]);
			code.instruction((rule.other ^ size) | (unsigned)operands[1].number << 10 | reg(0) << 5);
			return;
		}
		check_sizes(0, 1);
		code.instruction((opcode ^ size) | reg(1) << 16 | reg(0) << 5);
	}
	else if (form == "mov") {
		if (count != 2 || !is_register(0) || !(is_register(1) || is_number(1))) wrong();
		write(operands[0]);
		if (is_number(1)) {
			long long number = operands[1].number;
			if (operands[0].size == 4) {
				if (number < INT_MIN || number > UINT_MAX) wrong_number(operands[1]);
				number = (unsigned)number;
			}
			code.number_to(operands[0].reg, number);
			return;
		}
		check_sizes(0, 1);
		if (is_stack(operands[1])) code.instruction(0x91000000 | reg(1) << 5 | reg(0));
		else code.instruction((operands[0].size == 4 ? 0x2A0003E0 : 0xAA0003E0) | reg(1) << 16 | reg(0));
	}
	else if (form == "address") { //it's already prepared in the variable
		if (count != 2 || !is_plain(0) || operands[0].size != 8 || operands[1].kind != ASM_VARIABLE) wrong();
		access(0x38400000, 8, operands[0].reg, operands[1]);
	}
	else if (form == "memory") {
		if (count != 2 || !(is_plain(0) || (is_float(0) && opcode == 0))) wrong();
		int size = opcode != 0 ? (int)opcode : operands[0].size;
		if (opcode != 0 && (rule.other == 2 ? operands[0].size != 8 : operands[0].size != 4)) wrong();
		if (rule.other == 0) write(operands[1]);
		access(0x38000000 | (is_float(0) ? 1u << 26 : 0) | rule.other << 22, size, operands[0].reg, operands[1]);
	}
	else if (form == "ordered" || form == "exclusive") {
		size_t first = form == "exclusive" ? 1 : 0;
		if (count != first + 2 || !is_plain(0) || !is_plain(first) || operands[first + 1].kind != ASM_MEMORY) wrong();
		auto& place = operands[first + 1];
		if (place.number != 0) interpret->fail(place.token, "Offset %lld is too big", place.number);
		if (operands[first].size == 4) opcode ^= 1 << 30;
		if (first == 1) {
			if (operands[0].size != 4 || reg(0) == reg(1) || operands[0].reg == place.base) wrong();
			opcode |= reg(0) << 16;
		}
		code.instruction(opcode | place.base << 5 | reg(first));
	}
	else if (form == "floats") {
		if (count != 3 || !is_float(0) || !is_float(1) || !is_float(2)) wrong();
		check_sizes(0, 1);
		check_sizes(1, 2);
		code.instruction((operands[0].size == 4 ? opcode ^ 1 << 22 : opcode) | reg(2) << 16 | reg(1) << 5 | reg(0));
	}
	else { //float
		if (count != 2) wrong();
		bool is_mov = it->name == "fmov";
		if (!(is_float(0) || (is_mov && is_plain(0))) || !(is_float(1) || (is_mov && is_plain(1))) || (is_register(0) && is_register(1))) wrong();
		check_sizes(0, 1);
		bool is_small = operands[0].size == 4;
		if (is_register(0)) opcode = is_small ? 0x1E260000 : 0x9E660000;
		else if (is_register(1)) opcode = is_small ? 0x1E270000 : 0x9E670000;
		else if (is_small) opcode ^= 1 << 22;
		code.instruction(opcode | reg(1) << 5 | reg(0));
	}
}
