#include "AsmEncoder.h"

//name, form, opcode, prefix, size in memory, opcode for writing to memory. The same text is in compiler/asm.pyr
static const char* RULES =
	"add alu 0|or alu 1|adc alu 2|sbb alu 3|and alu 4|sub alu 5|xor alu 6|cmp alu 7|"
	"mov mov|lea lea|test test|xchg xchg|imul imul|bswap bswap|"
	"not one 2|neg one 3|mul one 4|div one 6|idiv one 7|inc step 0|dec step 1|"
	"rol shift 0|ror shift 1|rcl shift 2|rcr shift 3|shl shift 4|sal shift 4|shr shift 5|sar shift 7|"
	"push push|pop pop|jmp jmp|call call|movzx extend B6|movsx extend BE|movsxd extend BE|"
	"bsf get BC|bsr get BD|tzcnt get BC F3|lzcnt get BD F3|popcnt get B8 F3|xadd put C1|cmpxchg put B1|"
	"syscall plain F05|cpuid plain FA2|rdtsc plain F31|rdtscp plain F01F9|cqo plain 4899|cdq plain 99|cdqe plain 4898|"
	"nop plain 90|pause plain F390|mfence plain FAEF0|lfence plain FAEE8|sfence plain FAEF8|int3 plain CC|ud2 plain F0B|"
	"cld plain FC|std plain FD|clc plain F8|stc plain F9|"
	"movsb plain A4|movsw plain 66A5|movsq plain 48A5|stosb plain AA|stosw plain 66AB|stosd plain AB|stosq plain 48AB|"
	"lodsb plain AC|lodsw plain 66AD|lodsd plain AD|lodsq plain 48AD|scasb plain AE|scasw plain 66AF|scasd plain AF|scasq plain 48AF|"
	"cmpsb plain A6|cmpsw plain 66A7|cmpsq plain 48A7|"
	"rep prefix F3|repe prefix F3|repz prefix F3|repne prefix F2|repnz prefix F2|lock prefix F0|"
	"movss move 10 F3 4 11|movsd move 10 F2 8 11|movups move 10 0 10 11|movupd move 10 66 10 11|movaps move 28 0 10 29|movapd move 28 66 10 29|"
	"movdqa move 6F 66 10 7F|movdqu move 6F F3 10 7F|movd bits 6E 66 4 7E|movq bits 6E 66 8 7E|"
	"addss sse 58 F3 4|addsd sse 58 F2 8|addps sse 58 0 10|addpd sse 58 66 10|mulss sse 59 F3 4|mulsd sse 59 F2 8|mulps sse 59 0 10|mulpd sse 59 66 10|"
	"subss sse 5C F3 4|subsd sse 5C F2 8|subps sse 5C 0 10|subpd sse 5C 66 10|divss sse 5E F3 4|divsd sse 5E F2 8|divps sse 5E 0 10|divpd sse 5E 66 10|"
	"minss sse 5D F3 4|minsd sse 5D F2 8|minps sse 5D 0 10|minpd sse 5D 66 10|maxss sse 5F F3 4|maxsd sse 5F F2 8|maxps sse 5F 0 10|maxpd sse 5F 66 10|"
	"sqrtss sse 51 F3 4|sqrtsd sse 51 F2 8|sqrtps sse 51 0 10|sqrtpd sse 51 66 10|rcpps sse 53 0 10|rsqrtps sse 52 0 10|"
	"andps sse 54 0 10|andpd sse 54 66 10|andnps sse 55 0 10|andnpd sse 55 66 10|orps sse 56 0 10|orpd sse 56 66 10|xorps sse 57 0 10|xorpd sse 57 66 10|"
	"ucomiss sse 2E 0 4|ucomisd sse 2E 66 8|comiss sse 2F 0 4|comisd sse 2F 66 8|cvtss2sd sse 5A F3 4|cvtsd2ss sse 5A F2 8|"
	"cvtdq2ps sse 5B 0 10|cvttps2dq sse 5B F3 10|cvtdq2pd sse E6 F3 8|cvttpd2dq sse E6 66 10|"
	"unpcklps sse 14 0 10|unpckhps sse 15 0 10|unpcklpd sse 14 66 10|unpckhpd sse 15 66 10|"
	"paddb sse FC 66 10|paddw sse FD 66 10|paddd sse FE 66 10|paddq sse D4 66 10|psubb sse F8 66 10|psubw sse F9 66 10|psubd sse FA 66 10|psubq sse FB 66 10|"
	"pand sse DB 66 10|pandn sse DF 66 10|por sse EB 66 10|pxor sse EF 66 10|pmullw sse D5 66 10|pmuludq sse F4 66 10|"
	"pcmpeqb sse 74 66 10|pcmpeqw sse 75 66 10|pcmpeqd sse 76 66 10|pcmpgtb sse 64 66 10|pcmpgtw sse 65 66 10|pcmpgtd sse 66 66 10|"
	"punpcklbw sse 60 66 10|punpcklwd sse 61 66 10|punpckldq sse 62 66 10|punpcklqdq sse 6C 66 10|punpckhbw sse 68 66 10|punpckhwd sse 69 66 10|punpckhdq sse 6A 66 10|punpckhqdq sse 6D 66 10|"
	"shufps shuffle C6 0 10|shufpd shuffle C6 66 10|pshufd shuffle 70 66 10|pshuflw shuffle 70 F2 10|pshufhw shuffle 70 F3 10|"
	"cvtsi2ss from_int 2A F3|cvtsi2sd from_int 2A F2|cvttss2si to_int 2C F3 4|cvttsd2si to_int 2C F2 8|cvtss2si to_int 2D F3 4|cvtsd2si to_int 2D F2 8|"
	"pmovmskb mask D7 66|movmskps mask 50 0|movmskpd mask 50 66|";

static const char* CONDITIONS[] = { "o", "no", "b c nae", "ae nb nc", "e z", "ne nz", "be na", "a nbe", "s", "ns", "p pe", "np po", "l nge", "ge nl", "le ng", "g nle" };

const map<string, AsmEncoder::Rule>& AsmEncoder::rules() {
	static map<string, Rule> all;
	if (!all.empty()) return all;
	stringstream list(RULES);
	string line;
	while (getline(list, line, '|')) {
		stringstream words(line);
		string name;
		Rule rule;
		words >> name >> rule.form >> hex >> rule.opcode >> rule.prefix >> rule.size >> rule.store;
		all[name] = rule;
	}
	return all;
}

bool AsmEncoder::find_register(const string& name, AsmOperand& operand) {
	static const char* names[] = { "ax", "cx", "dx", "bx", "sp", "bp", "si", "di" };
	auto found = [&](int reg, int size) {
		operand.kind = ASM_REGISTER;
		operand.reg = reg;
		operand.size = size;
		return true;
	};
	for (int i = 0; i < 8; i++) {
		string word = names[i];
		if (name == "r" + word) return found(i, 8);
		if (name == "e" + word) return found(i, 4);
		if (name == word) return found(i, 2);
		if (name == (i < 4 ? word.substr(0, 1) : word) + "l") return found(i, 1);
	}
	for (int i = 0; i < 16; i++) {
		string number = to_string(i);
		if (name == "xmm" + number) {
			found(i, 16);
			operand.kind = ASM_FLOAT_REGISTER;
			return true;
		}
		if (i < 8) continue;
		if (name == "r" + number) return found(i, 8);
		if (name == "r" + number + "d") return found(i, 4);
		if (name == "r" + number + "w") return found(i, 2);
		if (name == "r" + number + "b") return found(i, 1);
	}
	return false;
}

AsmCode AsmEncoder::encode(const AST_Asm* ast) {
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
	if (depth != 0) interpret->fail(ast->token, "Stack must be the same at the end of #asm as at the start");
	code.finish_labels();
	result.code = image.code;
	return result;
}

//Names of constants are changed to numbers
void AsmEncoder::prepare(AsmOperand& operand) {
	if (operand.kind == ASM_VARIABLE) {
		auto& variable = variables[operand.variable];
		if (variable.is_number) {
			operand.kind = ASM_NUMBER;
			operand.number = variable.number;
		}
		else operand.size = variable.size;
	}
	if (operand.kind == ASM_MEMORY) {
		if (operand.base < 0 || operand.is_wrong) interpret->fail(operand.token, "Address can be only [register + register * number + number]");
		for (auto& name : operand.names) operand.number += name.second * variables[name.first].number;
		if (operand.number != (int)operand.number) interpret->fail(operand.token, "Offset %lld is too big", operand.number);
		use_register(operand.base);
		if (operand.index >= 0) use_register(operand.index);
	}
	if (operand.kind == ASM_REGISTER) use_register(operand.reg);
	if (operand.kind == ASM_FLOAT_REGISTER && operand.reg > 5) interpret->fail(operand.token, "Only xmm0 to xmm5 can be used, the others belong to the system");
}

static bool is_memory(const AsmOperand& operand) { return operand.kind == ASM_MEMORY || operand.kind == ASM_VARIABLE; }

//The instruction changes this operand
void AsmEncoder::write(const AsmOperand& operand) {
	if (operand.kind == ASM_REGISTER && operand.reg == RSP) wrong_stack();
	if (operand.kind == ASM_VARIABLE) result.written[variables[operand.variable].slot] = true;
}

void AsmEncoder::instruction(int opcode, int reg, const AsmOperand& operand, int flags, int immediate_size, long long number) {
	if (operand.kind == ASM_REGISTER || operand.kind == ASM_FLOAT_REGISTER) code.instruction(opcode, reg, (Reg)operand.reg, flags, immediate_size, number);
	else if (operand.kind == ASM_MEMORY) code.instruction(opcode, reg, Operand((Reg)operand.base, (Reg)operand.index, operand.scale, (int)operand.number), flags, immediate_size, number);
	else {
		const int UNKNOWN_OFFSET = 1 << 20;	//big, so there is place for 4 bytes
		code.instruction(opcode, reg, Operand(RSP, UNKNOWN_OFFSET), flags, immediate_size, number);
		result.places.push_back({ code.position() - immediate_size - 4, variables[operand.variable].slot, depth });
	}
}

//Opcode is for bigger operands, the one for bytes is one less
void AsmEncoder::sized(int opcode, int reg, const AsmOperand& operand, int size, int flags, int immediate_size, long long number) {
	int all = flags | (size == 8 ? X64Assembler::WIDE : size == 2 ? X64Assembler::PREFIX_66 : size == 1 ? X64Assembler::BYTE_REGISTERS : 0);
	instruction(size == 1 ? opcode - 1 : opcode, reg, operand, all, immediate_size, number);
}

int AsmEncoder::size_of(const AsmOperand& operand) {
	if (operand.size == 0) interpret->fail(operand.token, "Size of the operand is not known, write byte, word, dword or qword before it");
	return operand.size;
}

int AsmEncoder::common_size(const AsmOperand& a, const AsmOperand& b) {
	if (is_memory(a) && is_memory(b)) interpret->fail(it->token, "Variables are in memory too, so only one operand can be variable or address");
	if (b.kind == ASM_NUMBER || b.size == 0) return size_of(a);
	if (a.size == 0) return size_of(b);
	if (a.size != b.size) interpret->fail(it->token, "Operands have different sizes, %d and %d bytes", a.size, b.size);
	return a.size;
}

void AsmEncoder::check_number(const AsmOperand& operand, int size) {
	long long number = operand.number;
	bool fits = size == 1 ? number >= -128 && number <= 255 : size == 2 ? number >= -32768 && number <= 65535
		: size == 4 ? number >= INT_MIN && number <= UINT_MAX : number == (int)number;
	if (!fits) interpret->fail(operand.token, "Number %lld is too big for this instruction", number);
}

void AsmEncoder::encode(vector<AsmOperand> operands) {
	for (auto& prefix : it->prefixes) byte(rules().at(prefix).opcode);
	for (auto& operand : operands) prepare(operand);

	auto rule = rules().find(it->name);
	if (rule == rules().end()) {
		if (!encode_condition(operands)) interpret->fail(it->token, "Unknown instruction '%s'", it->name.c_str());
	}
	else if (it->name == "movsd" && operands.empty()) { //the same name has also instruction for texts
		byte(0xA5);
		result.used_registers |= 1 << RSI | 1 << RDI;
	}
	else encode_rule(rule->second, operands);
}

//jne, setne, cmovne
bool AsmEncoder::encode_condition(vector<AsmOperand>& operands) {
	auto& name = it->name;
	string start = name[0] == 'j' ? "j" : name.compare(0, 3, "set") == 0 ? "set" : name.compare(0, 4, "cmov") == 0 ? "cmov" : "";
	if (start.empty() || name.size() == start.size()) return false;
	int condition = -1;
	for (int i = 0; i < 16; i++)
		if ((string(" ") + CONDITIONS[i] + " ").find(" " + name.substr(start.size()) + " ") != string::npos) condition = i;
	if (condition < 0) return false;

	if (start == "j") {
		if (operands.size() != 1 || operands[0].kind != ASM_LABEL) wrong();
		if (!labels.count(operands[0].name)) interpret->fail(operands[0].token, "Label '%s' not found", operands[0].name.c_str());
		code.jump_if((Condition)condition, labels[operands[0].name]);
	}
	else if (start == "set") {
		if (operands.size() != 1 || !(is_memory(operands[0]) || operands[0].kind == ASM_REGISTER) || (operands[0].size != 1 && operands[0].size != 0)) wrong();
		write(operands[0]);
		instruction(0x90 + condition, 0, operands[0], X64Assembler::TWO_BYTES | X64Assembler::BYTE_REGISTERS);
	}
	else {
		if (operands.size() != 2 || operands[0].kind != ASM_REGISTER || operands[1].kind == ASM_NUMBER || operands[1].kind == ASM_FLOAT_REGISTER) wrong();
		int size = common_size(operands[0], operands[1]);
		if (size == 1) wrong();
		write(operands[0]);
		sized(0x40 + condition, operands[0].reg, operands[1], size, X64Assembler::TWO_BYTES);
	}
	return true;
}

static int prefix_flag(int prefix) {
	return prefix == 0x66 ? X64Assembler::PREFIX_66 : prefix == 0xF3 ? X64Assembler::PREFIX_F3 : prefix == 0xF2 ? X64Assembler::PREFIX_F2 : 0;
}

void AsmEncoder::encode_rule(const Rule& rule, vector<AsmOperand>& operands) {
	auto& form = rule.form;
	int count = (int)operands.size();
	auto is_register = [&](int i) { return operands[i].kind == ASM_REGISTER; };
	auto is_number = [&](int i) { return operands[i].kind == ASM_NUMBER; };
	auto is_place = [&](int i) { return is_register(i) || is_memory(operands[i]); };

	if (form == "prefix") wrong();
	if (form == "plain") {
		if (count != 0) wrong();
		string bytes;
		for (int rest = rule.opcode; rest != 0; rest >>= 8) bytes.insert(bytes.begin(), (char)rest);
		image.code += bytes;
		auto start = it->name.substr(0, 4);
		if (start == "movs" || start == "stos" || start == "lods" || start == "scas" || start == "cmps") result.used_registers |= 1 << RSI | 1 << RDI;
		if (it->name == "cpuid") use_register(RBX);
		return;
	}
	if (form == "jmp" || form == "call") {
		if (count != 1) wrong();
		if (form == "call") result.used_registers |= 1 << RSI | 1 << RDI | ASM_CHANGES_FLOATS; //called procedure can change them on Linux
		if (operands[0].kind == ASM_LABEL) {
			if (!labels.count(operands[0].name)) interpret->fail(operands[0].token, "Label '%s' not found", operands[0].name.c_str());
			code.jump(labels[operands[0].name]);
			return;
		}
		if (!is_place(0) || (operands[0].size != 8 && operands[0].size != 0)) wrong();
		instruction(0xFF, form == "call" ? 2 : 4, operands[0], 0);
		return;
	}
	if (form == "push" || form == "pop") {
		if (count != 1) wrong();
		if (form == "push" && is_number(0)) {
			check_number(operands[0], 8);
			byte(0x68);
			int number = (int)operands[0].number;
			image.code.append((const char*)&number, 4);
			depth += 8;
			return;
		}
		if (!is_place(0) || (operands[0].size != 8 && operands[0].size != 0)) wrong();
		if (form == "push") {
			if (is_register(0)) code.push((Reg)operands[0].reg);
			else instruction(0xFF, 6, operands[0], 0);
			depth += 8;
			return;
		}
		write(operands[0]);
		depth -= 8;		//address is computed after the change of the stack
		if (depth < 0) interpret->fail(it->token, "Stack must be the same at the end of #asm as at the start");
		if (is_register(0)) code.pop((Reg)operands[0].reg);
		else instruction(0x8F, 0, operands[0], 0);
		return;
	}

	if (form == "alu") {
		if (count != 2 || !is_place(0) || !(is_place(1) || is_number(1))) wrong();
		int size = common_size(operands[0], operands[1]);
		if (is_register(0) && operands[0].reg == RSP && it->name != "cmp") {
			if (!is_number(1) || size != 8 || (it->name != "add" && it->name != "sub") || operands[1].number % 8 != 0) wrong_stack();
			check_number(operands[1], 8);
			depth += (int)(it->name == "sub" ? operands[1].number : -operands[1].number);
			if (depth < 0) interpret->fail(it->token, "Stack must be the same at the end of #asm as at the start");
		}
		else if (it->name != "cmp") write(operands[0]);
		if (is_number(1)) {
			check_number(operands[1], size);
			long long number = operands[1].number;
			if (size == 1) sized(0x81, rule.opcode, operands[0], 1, 0, 1, number);
			else if (number == (int8_t)number) sized(0x83, rule.opcode, operands[0], size, 0, 1, number);
			else sized(0x81, rule.opcode, operands[0], size, 0, min(size, 4), number);
		}
		else if (is_register(1)) sized(rule.opcode * 8 + 1, operands[1].reg, operands[0], size);
		else sized(rule.opcode * 8 + 3, operands[0].reg, operands[1], size);
		return;
	}
	if (form == "mov") {
		if (count != 2 || !is_place(0) || !(is_place(1) || is_number(1))) wrong();
		int size = common_size(operands[0], operands[1]);
		write(operands[0]);
		if (is_number(1)) {
			if (is_register(0) && size == 8) {
				code.instruction_constant((Reg)operands[0].reg, operands[1].number);
				return;
			}
			check_number(operands[1], size);
			sized(0xC7, 0, operands[0], size, 0, min(size, 4), operands[1].number);
		}
		else if (is_register(1)) sized(0x89, operands[1].reg, operands[0], size);
		else sized(0x8B, operands[0].reg, operands[1], size);
		return;
	}
	if (form == "lea") {
		if (count != 2 || !is_register(0) || operands[0].size != 8 || !is_memory(operands[1])) wrong();
		write(operands[0]);
		instruction(operands[1].kind == ASM_VARIABLE ? 0x8B : 0x8D, operands[0].reg, operands[1], X64Assembler::WIDE);	//address of the variable is already prepared
		return;
	}
	if (form == "test" || form == "xchg") {
		if (count != 2 || !is_place(0) || !(is_place(1) || (is_number(1) && form == "test"))) wrong();
		int size = common_size(operands[0], operands[1]);
		if (is_number(1)) {
			check_number(operands[1], size);
			sized(0xF7, 0, operands[0], size, 0, min(size, 4), operands[1].number);
			return;
		}
		if (form == "xchg") { write(operands[0]); write(operands[1]); }
		int reg = is_register(1) ? 1 : 0;
		sized(form == "test" ? 0x85 : 0x87, operands[reg].reg, operands[1 - reg], size);
		return;
	}
	if (form == "imul" || form == "one") {
		if (count == 1) {
			if (!is_place(0)) wrong();
			int size = size_of(operands[0]);
			if (it->name == "neg" || it->name == "not") write(operands[0]);
			sized(0xF7, form == "imul" ? 5 : rule.opcode, operands[0], size);
			return;
		}
		if (form == "one" || count < 1 || count > 3 || !is_register(0) || operands[0].size == 1) wrong();
		auto& from = operands[count == 3 ? 1 : is_number(1) ? 0 : 1];
		if (from.kind != ASM_REGISTER && !is_memory(from)) wrong();
		int size = common_size(operands[0], from);
		write(operands[0]);
		auto& last = operands[count - 1];
		if (last.kind == ASM_NUMBER) {
			check_number(last, size);
			bool is_small = last.number == (int8_t)last.number;
			sized(is_small ? 0x6B : 0x69, operands[0].reg, from, size, 0, is_small ? 1 : min(size, 4), last.number);
			return;
		}
		if (count == 3) wrong();
		sized(0xAF, operands[0].reg, from, size, X64Assembler::TWO_BYTES);
		return;
	}
	if (form == "step") {
		if (count != 1 || !is_place(0)) wrong();
		write(operands[0]);
		sized(0xFF, rule.opcode, operands[0], size_of(operands[0]));
		return;
	}
	if (form == "shift") {
		if (count != 2 || !is_place(0)) wrong();
		int size = size_of(operands[0]);
		write(operands[0]);
		if (is_number(1)) {
			check_number(operands[1], 1);
			sized(0xC1, rule.opcode, operands[0], size, 0, 1, operands[1].number);
		}
		else if (is_register(1) && operands[1].reg == RCX && operands[1].size == 1) sized(0xD3, rule.opcode, operands[0], size);
		else interpret->fail(it->token, "Shift can be only number or register cl");
		return;
	}
	if (form == "bswap") {
		if (count != 1 || !is_register(0) || operands[0].size < 4) wrong();
		write(operands[0]);
		int reg = operands[0].reg;
		if (operands[0].size == 8 || reg >= 8) byte(0x40 | (operands[0].size == 8 ? 8 : 0) | (reg >= 8 ? 1 : 0));
		byte(0x0F);
		byte(0xC8 + (reg & 7));
		return;
	}
	if (form == "extend") {
		if (count != 2 || !is_register(0) || !is_place(1)) wrong();
		int size = operands[0].size, from = size_of(operands[1]);
		if (from >= size || (from == 4 && rule.opcode == 0xB6)) wrong();
		write(operands[0]);
		int flags = size == 8 ? X64Assembler::WIDE : size == 2 ? X64Assembler::PREFIX_66 : 0;
		if (from == 4) instruction(0x63, operands[0].reg, operands[1], flags);
		else instruction(from == 1 ? rule.opcode : rule.opcode + 1, operands[0].reg, operands[1], flags | X64Assembler::TWO_BYTES | (from == 1 ? X64Assembler::BYTE_REGISTERS : 0));
		return;
	}
	if (form == "get") {
		if (count != 2 || !is_register(0) || !is_place(1) || operands[0].size == 1) wrong();
		int size = common_size(operands[0], operands[1]);
		write(operands[0]);
		sized(rule.opcode, operands[0].reg, operands[1], size, X64Assembler::TWO_BYTES | prefix_flag(rule.prefix));
		return;
	}
	if (form == "put") {
		if (count != 2 || !is_place(0) || !is_register(1)) wrong();
		int size = common_size(operands[0], operands[1]);
		write(operands[0]);
		if (it->name == "xadd") write(operands[1]);
		sized(rule.opcode, operands[1].reg, operands[0], size, X64Assembler::TWO_BYTES);
		return;
	}
	encode_float(rule, operands);
}

void AsmEncoder::encode_float(const Rule& rule, vector<AsmOperand>& operands) {
	auto& form = rule.form;
	if (operands.size() != (form == "shuffle" ? 3 : 2)) wrong();
	auto& to = operands[0];
	auto& from = operands[1];
	const int flags = X64Assembler::TWO_BYTES | prefix_flag(rule.prefix);
	bool to_float = to.kind == ASM_FLOAT_REGISTER, from_float = from.kind == ASM_FLOAT_REGISTER;
	auto check_size = [&](const AsmOperand& operand, int size) {
		if (is_memory(operand) && operand.size != 0 && operand.size != size) interpret->fail(it->token, "Operands have different sizes, %d and %d bytes", size, operand.size);
	};

	if (form == "sse" || form == "shuffle" || form == "move") {
		if (form == "move" && is_memory(to) && from_float) {
			check_size(to, rule.size);
			write(to);
			instruction(rule.store, from.reg, to, flags);
			return;
		}
		if (!to_float || !(from_float || is_memory(from))) wrong();
		check_size(from, rule.size);
		if (form != "shuffle") {
			instruction(rule.opcode, to.reg, from, flags);
			return;
		}
		if (operands[2].kind != ASM_NUMBER) wrong();
		check_number(operands[2], 1);
		instruction(rule.opcode, to.reg, from, flags, 1, operands[2].number);
		return;
	}
	if (form == "bits") { //movd and movq
		int wide = rule.size == 8 ? X64Assembler::WIDE : 0;
		if (to_float && from_float && rule.size == 8) {
			instruction(0x7E, to.reg, from, X64Assembler::TWO_BYTES | X64Assembler::PREFIX_F3);
			return;
		}
		auto& other = to_float ? from : to;
		if (to_float == from_float || !(is_memory(other) || (other.kind == ASM_REGISTER && other.size == rule.size))) wrong();
		check_size(other, rule.size);
		if (!to_float) write(to);
		instruction(to_float ? rule.opcode : rule.store, to_float ? to.reg : from.reg, other, flags | wide);
		return;
	}
	if (form == "from_int") {
		if (!to_float || !(from.kind == ASM_REGISTER || is_memory(from))) wrong();
		int size = size_of(from);
		if (size < 4) wrong();
		instruction(rule.opcode, to.reg, from, flags | (size == 8 ? X64Assembler::WIDE : 0));
		return;
	}
	//to_int and mask
	if (to.kind != ASM_REGISTER || to.size < 4 || !(from_float || (is_memory(from) && form == "to_int"))) wrong();
	check_size(from, rule.size);
	write(to);
	instruction(rule.opcode, to.reg, from, flags | (to.size == 8 ? X64Assembler::WIDE : 0));
}
