#pragma once
#include "Interpret.h"
#include "Bytecode.h"
#include "TypeResolver.h"

class BytecodeRunner;

class BytecodeBuilder
{
private:
	enum Storage { STORAGE_REGISTER, STORAGE_LOCAL, STORAGE_GLOBAL };
	struct Variable {
		Storage storage;
		int index;		//register or offset in memory
		int procedure;	//index of procedure where it lives
	};

	//Place where can be value stored
	struct Place {
		AST_Type* type = NULL;
		int reg = -1;		//register of variable or -1 when it's in memory
		int address = -1;	//register with address
		long long offset = 0;
	};

	struct Loop {
		vector<int> breaks;		//jumps, they will be set at the end of the loop
		vector<int> continues;
		AST_Block* body;
		size_t break_scope;		//defers from this scope must run before the jump
		size_t continue_scope;
	};

	//Procedure with #block or #inline placed in the current procedure
	struct Expansion {
		AST_BlockCall* call;	//NULL for #inline
		AST_Procedure* procedure;
		Expansion* caller;		//where is the call written, NULL for normal procedure
		int procedure_index;
		size_t scope;			//the first one which belongs to it
		vector<int> ends;		//jumps behind it
		vector<shared_ptr<Loop>> loops = {};	//around the call, break i in the block can end them
		int results = -1;		//registers for returned values of #inline
		vector<int> result_memory;	//for structs
	};

	struct Deferred {
		AST_Block* body;
		Expansion* expansion;
		AST_Declaration* owned = NULL;	//variable which will be freed, then there is no body
	};

	Interpret* interpret;
	TypeResolver* types;
	Program program;

	unordered_map<AST_Declaration*, Variable> variables;
	unordered_map<AST_Procedure*, int> procedure_indexes;
	unordered_map<AST_Type*, AST_Procedure*> enum_names;
	map<string, vector<pair<AST_Type*, DataBlock*>>> descriptions;	//of types used as values by description_key, the same type has always the same one
	set<AST_Block*> built_modules;
	AST_Block* prelude = NULL;
	set<AST_Block*> prelude_modules;	//imported in prelude, only used procedures from them are built
	AST_Block* runtime = NULL;		//only for exe
	const ValueKind KIND_POINTER;

	//State of procedure which is just now building
	int current = -1;
	//Value written elsewhere (constant, default value) belongs to the line where it's used
	struct SameLine {
		BytecodeBuilder& builder;
		Token* where;
		Token* caller;
		SameLine(BytecodeBuilder* builder) : builder(*builder), where(builder->where), caller(builder->caller) { if (caller == NULL) builder->caller = where; }
		~SameLine() { builder.where = where; builder.caller = caller; }
	};

	Token* where = NULL;
	Token* caller = NULL;	//call of procedure with #caller, it's used instead of where
	int next_register = 0;
	int next_memory = 0;
	vector<shared_ptr<Loop>> loops;
	vector<vector<Deferred>> scopes;	//opened blocks
	bool in_defer = false;
	Expansion* defer_expansion = NULL;	//where is this defer written
	Expansion* expansion = NULL;	//in which is written the code which is just now building
	unordered_map<AST_Declaration*, Expansion*> expansions;	//for #block parameters
	bool check_indexes = true;

	set<int> memory_lines;	//lines of main file where should be memory printed
	set<int> used_lines;
	bool memory_at_end = false;
	const char* main_file = NULL;
	int last_line = -1;

	int emit(Bytecode_Instruction instruction, int r, int a = -1, int b = -1, long long imm = 0);
	int emit_typed(TypedInstruction instruction, ValueKind kind, int r, int a = -1, int b = -1, long long imm = 0);
	void set_jump(int instruction) { program.code[instruction].imm._s64 = (long long)program.code.size(); }
	void set_jumps(const vector<int>& instructions) { for (int it : instructions) set_jump(it); }

	void add_variable_info(AST_Declaration* declaration, AST_Type* type, const Variable& variable);
	bool is_default(AST_Declaration* parameter, AST_Expression* value);
	int build_argument(AST_Declaration* parameter, AST_Type* type, AST_Expression* value, bool is_foreign = false);
	void show_constant(AST_Declaration* declaration, AST_Type* type);
	void set_variable_ready(AST_Declaration* declaration);
	void close_variables(size_t first);
	void print_memory_on_line(Token* token);

	int new_register(int count = 1);
	int new_memory(int size);
	int constant(long long value);
	int constant_float(double value, AST_Type* type);
	int constant_string(const string& text);
	int constant_type(AST_Type* type);
	DataBlock* description_of(AST_Type* type);
	void fill_description(DataBlock* block, AST_Type* type);
	int build_description_member(int description, const char* name);
	ValueKind kind_of(AST_Type* type);

	int procedure_index(AST_Procedure* procedure);
	int runtime_procedure(const char* name);
	int call_runtime(const char* name, const vector<int>& arguments);	//register with result
	void build_startup();
	int build_string_from_c(int pointer);
	int build_enum_name(AST_Enum* type, int reg);
	bool is_in_runtime(Token* token);
	bool find_entry_points(AST_Block* main_block);
	void check_exports(const vector<AST_Block*>& modules);
	void check_export(AST_Declaration* declaration);
	void add_exports();
	void add_export_procedure(ExportedProcedure& exported);
	void build_export(const ExportedProcedure& exported);
	void build_procedure(int index);

	void check_redefinition(AST_Block* block);
	void build_statements(AST_Block* block);
	void build_module(AST_Block* block);
	void build_block(AST_Block* block);
	void build_statement(AST_Expression* expression);
	void build_declaration(AST_Declaration* declaration);
	void build_param_list(AST_Declaration* declaration);
	void build_list(AST_Block* list, AST_Type* type, int address, long long offset);
	AST_Expression* list_of(AST_Expression* value, AST_Type* type);
	int build_list_value(AST_Block* list, AST_Type* type);	//{ 1, 2 } in temporary memory
	int build_variant(AST_Type* type, AST_Declaration* member, AST_Expression* value);	//.Circle(2.5) in temporary memory, value is NULL for the ones without it
	int load_tag(int address, AST_Type* type);				//number of the value which is in the enum, -1 for other types
	int jump_if_other(int tag, AST_Declaration* member, AST_Type* type);	//jump for enum with other value, -1 for other types
	void build_member(const Place& place, AST_Expression* value);
	void build_defaults(AST_Type* type, int address, long long offset, long long first = 0);	//default values of members, array from the element first
	int build_part(AST_Array* index);				//a[1..2]
	int build_enum_values(AST_Array* type);
	int build_choice(AST_Condition* condition, AST_Type* type);	//if a then b else c
	void check_format(AST_Unary* call);				//print("%d", x)
	void build_condition(AST_Condition* condition);
	void build_block_call(AST_BlockCall* block_call);
	void build_given_block(AST_Unary* call, AST_Declaration* parameter);
	void build_parameter(AST_Declaration* parameter, AST_Type* type, AST_Expression* value);
	void check_cases(AST_Block* block);
	void build_defer(AST_Defer* defer);
	void build_deferred(const Deferred& deferred);
	void run_defers(size_t first_scope);
	void build_jump(AST_Jump* jump);
	void build_own_for(AST_For* ast_for, AST_Type* type);	//by operator for
	void place_procedure(AST_BlockCall* block_call, AST_Procedure* original, AST_Procedure* procedure, AST_Declaration* block);
	AST_Ident* hidden_variable(AST_Type* type, int reg, Token* token, AST_Block* scope);
	int build_own_set(AST_Array* index, AST_Procedure* setter, AST_Expression* value);
	int build_own_change(AST_Array* index, AST_Procedure* setter, int operation, AST_Expression* right, Token* token);
	void check_return(AST_Procedure* procedure, int errors);
	bool always_ends(AST_Expression* expression, bool is_complete = false);
	void build_asm(AST_Asm* code);
	void build_error(AST_Stored* error);
	void build_assert(AST_Stored* check);
	void check_asserts();
	Loop build_loop_body(AST_Block* block, size_t break_scope);
	void build_while(AST_While* ast_while);
	void build_for(AST_For* ast_for);
	void build_members_for(AST_For* ast_for);
	void build_return(AST_Return* ast_return);

	Place new_variable(AST_Declaration* declaration, AST_Type* type);
	Place place_of_variable(AST_Declaration* declaration, Token* token);
	Place place_of(AST_Expression* expression);
	AST_Expression* with_place(AST_Expression* expression, bool is_changed);

	//Address of value from operator [], nobody can change it because it's only copy
	struct IndexCopy { int procedure, reg, position; Token* token; };
	vector<IndexCopy> index_copies;
	map<pair<int, int>, bool> changed_parameters;	//by procedure and index of parameter
	Token* copied_index(AST_Expression* expression);
	bool changes_memory(int procedure, int reg, int position);
	void check_copied();
	Place place_of_member(AST_Binary* binary);
	Place place_of_index(AST_Array* index);
	//Value of #run, it's made by the procedure when BytecodeRunner needs it for the first time. Uses are waiting for it
	struct Run {
		AST_Stored* node;
		string key;
		vector<int> uses;		//instructions
		int procedure = -1;
		bool is_running = false;
		bool is_ready = false;
		int kind = CONSTANT_NUMBER;	//the value
		long long number = 0;
	};
	vector<Run> runs;
	vector<AST_Stored*> asserts;	//#assert waiting for #run
	struct Embedded {
		const StringValue* text = NULL;
		const DataBlock* block = NULL;
	};
	vector<Embedded> embedded;
	map<string, int> run_counts;
	int built_procedures = 1;
	bool is_stopped = false;	//#compile_error was in this procedure, the rest of it isn't built

	//Copying of the value from memory of the program to data of the exe
	struct CopiedBlock {
		const char* from;
		AST_Type* type;
		long long count;
		DataBlock* block;
	};
	vector<CopiedBlock> copied;		//it can be waiting there
	map<tuple<const char*, AST_Type*, long long>, DataBlock*> copied_blocks;
	BytecodeRunner* runner = NULL;	//only for #run

	int build_stored(AST_Stored* stored);
	void add_run(AST_Stored* stored);
	int build_run(int index);
	void build_procedures();
	void evaluate_run(int index);
	DataBlock* copy_block(const char* from, AST_Type* type, long long count);
	void copy_value(const char* from, AST_Type* type, DataBlock& block, size_t offset);
	void copy_flat(const char* from, AST_Type* type, char* to);
	void set_uses(const Run& run);
	void find_text_procedures();
	int build_view(int address, AST_Type* array);						//s64[3] to s64[]
	bool is_short_lived(AST_Expression* expression, bool with_locals);	//its memory is used again after the statement or the procedure
	void check_view(AST_Expression* value, AST_Type* type, bool is_return = false);
	AST_Ident* local_variable(AST_Expression* place);
	void check_returned_address(AST_Expression* value, AST_Type* type);
	void check_index(int index, int count, long long known_count = 0);
	int load(const Place& place);
	void store(const Place& place, int value);

	int build_expression(AST_Expression* expression);	//register with value, or with address for struct and array
	const char* copy_hint(AST_Type* from, AST_Type* to);
	int build_value(AST_Expression* expression, AST_Type* type, bool is_foreign = false); //the same converted to type
	int build_truth(AST_Expression* expression);		//0 or 1
	int keep_value(int reg, AST_Expression* next);
	int build_ident(AST_Ident* ident);
	int build_binary(AST_Binary* binary);
	int build_compare(int left, int right, AST_Type* type, bool is_equal);	//struct #compare
	void compare_parts(int left, int right, AST_Type* type, vector<int>& differences);
	int build_operation(int operation, int left, int right, AST_Type* type);
	int build_assigment(AST_Binary* binary);

	//Types with operator free and =. Every variable owns its value: it's freed at the end of the block, the old one is freed before assigment
	//and copying calls operator =. Value from call isn't copied, it's only moved, and so is variable in return
	vector<AST_Declaration*> owned_by_block;	//variables which are freed at the end of the next block: parameters and variables of loop
	vector<AST_Declaration*> returned_owners;	//variables which are just now returned, so they aren't freed
	AST_Expression* stored_value = NULL;		//somebody will own value of this expression
	void own(AST_Declaration* declaration);		//it will be freed at the end of the opened block
	AST_Declaration* owned_variable(AST_Expression* expression, size_t first_scope);
	bool is_new_value(AST_Expression* expression);
	void check_owner(AST_Expression* expression, AST_Type* type);
	int free_unused(AST_Unary* call, AST_Procedure* procedure, int first);
	void call_owner(AST_Procedure* procedure, int first, int second = -1);
	int member_address(int address, AST_Declaration* member);
	void build_free(int address, AST_Type* type);
	int copy_owned(int value, AST_Type* type);	//address of the copy, for normal types it's the same value
	void build_copy(int to, int from, AST_Type* type);
	void build_elements(AST_Array* type, int address, int from);
	int build_logic(AST_Binary* binary);
	int build_unary(AST_Unary* unary);
	int build_call(AST_Unary* call);
	int build_call_procedure(AST_Procedure* procedure, const vector<AST_Expression*>& arguments, AST_Unary* call = NULL);
	void collect_texts(AST_Expression* expression, AST_Operator* op, vector<AST_Expression*>& parts);
	AST_Procedure* find_join(AST_Operator* op);			//NULL when the operator isn't + for strings from prelude
	int build_join(AST_Binary* binary, AST_Operator* op);	//-1 when it must be normal call of the operator
	int build_value_call(AST_Unary* call);	//called procedure is value
	int build_procedure_value(AST_Procedure* procedure);
	int build_callback(AST_Procedure* procedure, Token* token);
	int copy_results(int first, const vector<AST_Type*>& returned);
	int build_call(AST_Procedure* procedure, int first, int count);	//arguments are already in registers
	bool can_be_inlined(AST_Procedure* procedure);
	struct Inlined { AST_Procedure* procedure; int count, size; };
	vector<Inlined> inlined;	//procedures with #inline and how many times they were placed
	void add_inlined(AST_Procedure* procedure, int size);
	void check_inlined();
	int build_inline_call(AST_Procedure* original, const vector<AST_Expression*>& arguments, AST_Unary* call);
	int build_intrinsic(AST_Procedure* procedure, AST_Expression* argument);
	void print_text(const string& text);
	void print_value(int value, AST_Type* type);	//struct and array with content
	void print_basic(int value, AST_Type* type);
	vector<AST_Type*> printed_types;				//structs around the printed value, it can contain itself through s64[]
	int convert(int reg, AST_Type* from, AST_Type* to, bool is_cast);
	int build_letter_count(int letter);
	int convert_returned(int reg, AST_Type* from, AST_Type* to, Token* token);
public:
	BytecodeBuilder(Interpret* interpret, TypeResolver* types);
	void show_variables() { program.with_variables = true; }	//for debugger
	void print_memory_at_end() { memory_at_end = true; }
	void print_memory_on_line(int line) { memory_lines.insert(line); }
	bool needs_values() { return !runs.empty(); }
	void evaluate_runs();						//directly in this process, call it after build
	void take_values(BytecodeBuilder& other);	//when this program is for other system than the compiler. The other one must exist as long as this one
	void disable_checks() { check_indexes = false; }		//indexes of arrays and strings
	Program& build(const vector<AST_Block*>& modules); //main block is first
};
