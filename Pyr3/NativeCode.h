#pragma once
#include "Bytecode.h"

//Bytecode of one procedure prepared for generating of machine code, it's same for all processors
struct NativeInstruction : ByteCode {
	int typed = -1;				//TypedInstruction or -1
	ValueKind kind = KIND_S64;
	bool constant = false;		//imm is used instead of the last operand (a for STORE, b for others)
	long long value = 0;		//of this constant
	bool fused = false;			//result of comparison is used only by the next jump
	vector<int> arguments;		//registers for OP_CALL, OP_CALL_FOREIGN, OP_CALL_VALUE and OP_RETURN
	vector<int> results;		//registers with results of OP_CALL
	bool removed = false;
};

struct RegisterRange {
	int first = INT_MAX;		//instructions where it has value, -1 for parameters
	int last = -1;
	double weight = 0;			//how often it's used
	bool is_used() const { return first != INT_MAX; }
};

class NativeCode {
private:
	typedef vector<bool> Set;
	struct Block {
		int start, end;
		vector<int> next;
		Set live;			//at the end
	};

	vector<Block> blocks;
	int shared_count;			//registers behind them have value only in one block

	void find_blocks();
	void remove_unreachable();
	void use_constants();
	void find_live();
	bool remove_useless();
	void use_originals();
	void split_registers();
	bool is_live_after(const Block& block, int reg) { return reg < shared_count && block.live[reg]; }
	void fuse_jumps();
	void find_ranges();
	void keep_registers();
	Set live_before(const Block& block);
public:
	vector<NativeInstruction> code;		//imm of jumps is index here
	vector<bool> is_target;				//something jumps here
	vector<RegisterRange> ranges;		//for every register
	int parameter_count;
	vector<bool> kept;					//registers with variables for debugger, they are always on the stack

	//results are counts of returned values for all procedures
	NativeCode(const Program& program, int procedure, int end, const vector<int>& results);
};
