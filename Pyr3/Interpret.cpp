#include "Interpret.h"
#include "Target.h"
#include <algorithm>

Interpret::Interpret(const Target* target, bool is_direct_run) : target(target), is_direct_run(is_direct_run), pointer_size(target != NULL ? target->pointer_size : sizeof(void*)) {
	type_void = create_type(AST_Type_void, 0);
	type_pointer = create_type(AST_Type_pointer, pointer_size);
	type_string = create_type(AST_Type_string, pointer_size);
	type_definition = create_type(AST_Type_definition, pointer_size);
	type_bool = create_type(AST_Type_bool, 1);
	type_char = create_type(AST_Type_char, 1);
	type_rune = create_type(AST_Type_rune, 4);
	type_float = create_type(AST_Type_float, 4);
	type_f64 = create_type(AST_Type_f64, 8);

	type_s8 = create_type(AST_Type_s8, 1);
	type_s16 = create_type(AST_Type_s16, 2);
	type_s32 = create_type(AST_Type_s32, 4);
	type_s64 = create_type(AST_Type_s64, 8);

	type_u8 = create_type(AST_Type_u8, 1);
	type_u16 = create_type(AST_Type_u16, 2);
	type_u32 = create_type(AST_Type_u32, 4);
	type_u64 = create_type(AST_Type_u64, 8);
}

AST_Type_Definition* Interpret::create_type(int internal_type, int size) {
	auto type = arena.make<AST_Type_Definition>();
	type->internal_type = internal_type;
	type->size = size;
	return type;
}

const char* Interpret::keep_string(const string& text) {
	strings.push_back(text);
	return strings.back().c_str();
}

const string& Interpret::keep_code(const string& code) {
	strings.push_back(code);
	return strings.back();
}

//Colors of the console, 0 is normal one
const WORD COLOR_NONE = 0;
const WORD COLOR_GRAY = FOREGROUND_INTENSITY;
const WORD COLOR_WHITE = FOREGROUND_INTENSITY | FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE;
const WORD COLOR_RED = FOREGROUND_INTENSITY | FOREGROUND_RED;
const WORD COLOR_YELLOW = FOREGROUND_INTENSITY | FOREGROUND_RED | FOREGROUND_GREEN;
const WORD COLOR_CYAN = FOREGROUND_INTENSITY | FOREGROUND_GREEN | FOREGROUND_BLUE;

struct ColorText {
	WORD color;
	string text;
};

const size_t MAX_CODE_WIDTH = 110;	//longer line is cut around the token

//   12 |     print(x + 1);
//      |           ^
static vector<ColorText> marked_code(Token* token, WORD color) {
	auto& code = *token->code;
	size_t start = token->position;
	while (start > 0 && code[start - 1] != '\n') start--;
	if (start == 0 && code.compare(0, 3, "\xEF\xBB\xBF") == 0) start = 3;
	size_t end = code.find_first_of("\r\n", token->position);
	if (end == string::npos) end = code.size();

	vector<string> letters; //letter in UTF-8 can have more bytes, tab is 4 spaces
	size_t first = 0, last = 0;
	for (size_t i = start; i < end; i++) {
		if (i == token->position) first = letters.size();
		if (code[i] == '\t') letters.insert(letters.end(), 4, " ");
		else if ((code[i] & 0xC0) == 0x80 && !letters.empty()) letters.back() += code[i];
		else letters.push_back((unsigned char)code[i] < ' ' ? " " : string(1, code[i]));
		if (i < token->position + token->length) last = letters.size();
	}
	if (all_of(letters.begin(), letters.end(), [](auto& it) { return it == " "; })) return {}; //end of file
	if (token->position >= end) first = letters.size();
	last = max(last, first + 1);

	size_t from = 0;
	size_t to = letters.size();
	if (to > MAX_CODE_WIDTH) {
		from = first > MAX_CODE_WIDTH / 2 ? min(first - MAX_CODE_WIDTH / 2, to - MAX_CODE_WIDTH) : 0;
		to = from + MAX_CODE_WIDTH;
	}
	last = min(last, max(to, first + 1));

	auto part = [&](size_t a, size_t b) {
		string text;
		for (size_t i = a; i < min(b, to); i++) text += letters[i];
		return text;
	};
	string number = to_string(token->row);
	if (number.size() < 5) number.insert(0, 5 - number.size(), ' ');
	string dots = from > 0 ? "..." : "";
	return {
		{ COLOR_GRAY, number + " | " }, { COLOR_NONE, dots + part(from, first) }, { color, part(first, last) },
		{ COLOR_NONE, part(last, to) + (to < letters.size() ? "..." : "") + "\n" },
		{ COLOR_GRAY, string(number.size(), ' ') + " | " }, { color, string(dots.size() + first - from, ' ') + "^" + string(last - first - 1, '~') }, { COLOR_NONE, "\n" }
	};
}

string place_text(Token* token) {
	return fs::u8path(token->file_name).filename().u8string() + ":" + to_string(token->row) + "," + to_string(token->column) + " ";
}

string marked_text(Token* token, bool colors) {
	string text;
	if (token->code == NULL) return text;
	for (auto& it : marked_code(token, COLOR_RED)) {
		if (!colors || it.color == COLOR_NONE) text += it.text;
		else text += (it.color == COLOR_RED ? "\x1b[91m" : "\x1b[90m") + it.text + "\x1b[0m";
	}
	return text;
}

bool use_color_texts() {
	HANDLE console = GetStdHandle(STD_OUTPUT_HANDLE);
	DWORD mode = 0;
	if (!GetConsoleMode(console, &mode) || GetEnvironmentVariableA("NO_COLOR", NULL, 0) != 0) return false;
	return SetConsoleMode(console, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0;
}

void print_report(const char* kind, Token* token, const string& message, bool with_code) {
	WORD color = strstr(kind, "error") != NULL ? COLOR_RED : strcmp(kind, "warning") == 0 ? COLOR_YELLOW : COLOR_CYAN;

	vector<ColorText> output = { { COLOR_NONE, "\n" } };
	if (token != NULL)
		output.push_back({ COLOR_WHITE, place_text(token) });
	output.push_back({ color, string(kind) + ":" });
	output.push_back({ COLOR_NONE, " " + message + "\n" });
	if (with_code && token != NULL && token->code != NULL)
		for (auto& it : marked_code(token, color)) output.push_back(it);

	HANDLE console = GetStdHandle(STD_OUTPUT_HANDLE);
	CONSOLE_SCREEN_BUFFER_INFO info = {};
	bool colors = GetConsoleScreenBufferInfo(console, &info) && GetEnvironmentVariableA("NO_COLOR", NULL, 0) == 0;
	const WORD background = info.wAttributes & 0xF0;

	fflush(stdout);
	for (auto& it : output) {
		bool visible = it.color != COLOR_NONE && it.color != background >> 4; //for example white on white
		if (colors && visible) SetConsoleTextAttribute(console, background | it.color);
		fwrite(it.text.data(), 1, it.text.size(), stdout);
		fflush(stdout);
		if (colors && visible) SetConsoleTextAttribute(console, info.wAttributes);
	}
}

void Interpret::report(const char* kind, Token* token, const char* message, va_list args) {
	va_list copy;
	va_copy(copy, args);
	string text(vsnprintf(NULL, 0, message, copy) + 1, '\0');
	va_end(copy);
	vsnprintf(&text[0], text.size(), message, args);
	text.pop_back();
	if (strcmp(kind, "error") == 0) is_repeated = token != NULL && !reported.insert({ token, text }).second;
	if (is_repeated && strcmp(kind, "warning") != 0) return;
	print_report(kind, token, text, strcmp(kind, "info") != 0);
}

void Interpret::report_error(Token* token, const char* message, ...) {
	error_count++;

	va_list args;
	va_start(args, message);
	report("error", token, message, args);
	va_end(args);
}

void Interpret::report_warning(Token* token, const char* message, ...) {
	va_list args;
	va_start(args, message);
	report("warning", token, message, args);
	va_end(args);
}

void Interpret::report_info(Token* token, const char* message, ...) {
	va_list args;
	va_start(args, message);
	report("info", token, message, args);
	va_end(args);
}

void Interpret::fail(Token* token, const char* message, ...) {
	error_count++;

	va_list args;
	va_start(args, message);
	report("error", token, message, args);
	va_end(args);

	throw CompileError();
}

void AST_Literal::set_place(const Place& place) {
	value_type = location == LOCATION_LINE || location == LOCATION_COLUMN ? LITERAL_NUMBER : LITERAL_STRING;
	switch (location) {
	case LOCATION_FILE:			string_value = fs::u8path(place.token->file_name).filename().u8string(); break;
	case LOCATION_LINE:			integer_value = place.token->row; break;
	case LOCATION_COLUMN:		integer_value = place.token->column; break;
	case LOCATION_PROCEDURE:	string_value = place.procedure; break;
	}
}

int assigned_operation(int operation) {
	switch (operation) {
	case BINOP_PLUS_ASIGN:			return BINOP_PLUS;
	case BINOP_MINUS_ASIGN:			return BINOP_MINUS;
	case BINOP_TIMES_ASIGN:			return BINOP_TIMES;
	case BINOP_DIV_ASIGN:			return BINOP_DIV;
	case BINOP_MOD_ASIGN:			return BINOP_MOD;
	case BINOP_AND_ASIGN:			return BINOP_BITWISE_AND;
	case BINOP_OR_ASIGN:			return BINOP_BITWISE_OR;
	case BINOP_XOR_ASIGN:			return BINOP_BITWISE_XOR;
	case BINOP_SHIFT_LEFT_ASIGN:	return BINOP_SHIFT_LEFT;
	case BINOP_SHIFT_RIGHT_ASIGN:	return BINOP_SHIFT_RIGHT;
	}
	return 0;
}
