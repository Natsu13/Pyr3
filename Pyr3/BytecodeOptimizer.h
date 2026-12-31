#pragma once
#include "VariableNotes.h"

//Changes finished bytecode to shorter one which does the same, for normal run and also for exe:
// - numbers known already now are computed: 2 * 10 * 3
// - the same computation, reading of memory or check of index isn't repeated when nothing could change it
// - useless copies, computations without result and code which can't run are removed
// - members of struct, slices and other small variables in memory are in registers when nobody needs their address
// - constants and longer computations which are always the same are done only once before the loop, its condition is at the end
// - small procedures which call nothing and can't end with error are placed instead of the call
// - texts joined one after another are one join: text = text + "a"; text = text + b;
//Otherwise is every procedure optimized alone. Compiler in Pyr has the same in optimizer.pyr, both must make the same code
class BytecodeOptimizer {
private:
	struct Instruction : ByteCode {
		int origin;				//index in the original procedure
		bool removed = false;
		int before = -1, behind = -1;	//notes about variables
	};
	typedef vector<uint64_t> Set;	//of registers
	struct Block {
		int start, end;
		vector<int> next;
		bool continues = false;	//it runs only after the previous block, so everything known there is still true
		Set live;				//registers which will be still read, at the end
		Set live_before;		//and at the start
	};

	//Everything what is computed in one block has its number, copy has the same number as the original
	enum Base { BASE_UNKNOWN, BASE_LOCAL, BASE_GLOBAL };
	struct Value {
		int home = -1;			//register where it is, -1 when it was overwritten
		bool is_number = false;
		long long number = 0;
		int opposite = -1;		//this is NOT of that value
		Base base = BASE_UNKNOWN;	//address in memory of procedure or in globals
		long long offset = 0;
		long long inside = 0;	//place in the variable which starts there, only for find_variables
	};
	struct Known {				//instruction which was already done
		Bytecode_Instruction instruction;
		int a, b;				//values
		long long imm;
		int result;				//value
		int size;				//of the read memory, 0 for others
		bool removed;
	};
	struct Member {				//part of variable which is read or written alone
		long long offset;
		ValueKind kind;
		int reg;
	};
	struct Variable {			//in memory of the procedure
		long long start;
		bool in_memory = false;	//something needs its address
		bool is_accessed = false;
		vector<Member> members;
	};
	struct Access {				//which variables the instruction uses, -1 for other memory
		int target = -1, source = -1;
		long long to = 0, from = 0;	//places in them
	};
	struct Loop {
		int start, end;			//the last instruction jumps to the first one
		vector<ByteCode> constants;
	};
	struct Join {				//call which joins texts
		int place;
		int result;				//value
		vector<int> parts;		//values
		vector<int> stores;		//instructions which save the parts to the list, empty for concat
		int next = -1;			//its result is part of this join
		int part = -1;			//the part from the previous join
		bool is_used = false;	//the previous join is already chosen
	};

	Program& program;
	bool is_exe;
	bool is_web;
	int pointer_size;
	ValueKind pointer_kind;
	vector<int> results;		//counts of returned values for all procedures

	vector<vector<ByteCode>> small_codes;	//code of the procedures which can be placed instead of the call, empty for others
	struct Area { int start, end; };
	vector<Area> areas;			//memory of the placed ones

	ProcedureCode* procedure = NULL;
	vector<Instruction> code;	//of this procedure, imm of jumps is index here
	vector<Block> blocks;
	vector<Value> values;
	vector<int> register_values;
	vector<Known> known;
	vector<Variable> variables;
	vector<Access> accesses;	//for every instruction
	map<int, vector<ByteCode>> added;	//new instructions before the given places
	VariableNotes notes;
	map<int, int> loop_ends;	//what is added before start of loop is out of the loop

	template<class F> void visit_uses(ByteCode& it, F visit);
	template<class F> void visit_results(ByteCode& it, F visit);
	static int typed(const ByteCode& it) { return it.instruction < OP_ADD_S8 ? -1 : (it.instruction - OP_ADD_S8) % TYPED_COUNT; }
	static ValueKind kind(const ByteCode& it) { return (ValueKind)((it.instruction - OP_ADD_S8) / TYPED_COUNT); }
	static bool is_jump(const ByteCode& it) { return it.instruction == OP_JUMP || it.instruction == OP_JUMP_IF || it.instruction == OP_JUMP_IF_NOT; }
	static bool is_pure(const ByteCode& it);
	static bool has(const Set& set, int reg) { return (set[reg / 64] >> (reg % 64) & 1) != 0; }
	static void add(Set& set, int reg) { set[reg / 64] |= 1ULL << (reg % 64); }
	static void remove(Set& set, int reg) { set[reg / 64] &= ~(1ULL << (reg % 64)); }

	void optimize(int index, int end, vector<ByteCode>& result);
	bool can_be_placed(const ProcedureCode& called, int end);
	void place_small();
	void start_notes();
	void save_notes(int start);
	void add_note(int& row, int variable, NoteKind kind, int offset, int size, int reg);
	void move_notes(const Block& block, int place, int reg, NoteKind kind = NOTE_LOST, int new_reg = -1, long long number = 0);
	void skip_notes(int skipped, int place);
	void add_member_notes();
	void compact();
	void add_before(int place, Bytecode_Instruction instruction, int r, int a, int b, long long imm);
	void find_blocks();
	void find_live();
	bool clean_jumps();
	void remove_unreachable();

	void start_block();
	int new_value(int reg);
	int value_of(int reg);
	void set_value(int reg, int value, const Block& block);
	void set_number(Instruction& it, long long number);
	void number_values(const Block& block);
	void simplify(Instruction& it);
	bool compute(int operation, ValueKind kind, long long a, long long b, long long* result);
	void forget_memory(int address, long long offset, int size);

	bool remove_useless();
	bool join_original(const Block& block, int move, int first);

	bool move_to_registers();
	void find_variables();
	void find_variables(const Block& block);
	int variable_at(long long start);
	void add_member(Variable& variable, long long offset, ValueKind kind);
	void check_range(Variable& variable, long long from, long long size);
	void fill_range(Variable& variable, long long from, long long size);
	void check_copy(const Access& access, long long size);
	int member_count();

	vector<Loop> find_loops();
	void move_constants();
	void clean_loops();
	bool can_leave_loop(const Loop& loop, const vector<bool>& changed, int first, int place, int depth);
	int move_from_loop(const Loop& loop, const vector<bool>& changed, int first, int place);
	int find_change(int reg, int first, int place);
	void move_computations();
	void turn_loops();

	bool join_texts(const Block& block);
	void find_joins(const Block& block, vector<Join>& joins, vector<int>& uses, vector<bool>& harmless);
public:
	BytecodeOptimizer(Program& program, int pointer_size, bool is_exe, bool is_web)
		: program(program), is_exe(is_exe), is_web(is_web), pointer_size(pointer_size), pointer_kind(pointer_size == 8 ? KIND_U64 : KIND_U32) {}
	void optimize();
};
