#include "Lexer.h"
#include <charconv>

static const unordered_map<string, int> keywords = {
	{ "if", TOKEN_KEYWORD_IF },				{ "else", TOKEN_KEYWORD_ELSE },
	{ "for", TOKEN_KEYWORD_FOR },			{ "while", TOKEN_KEYWORD_WHILE },
	{ "switch", TOKEN_KEYWORD_SWITCH },		{ "case", TOKEN_KEYWORD_CASE },
	{ "return", TOKEN_KEYWORD_RETURN },		{ "defer", TOKEN_KEYWORD_DEFER },
	{ "break", TOKEN_KEYWORD_BREAK },		{ "continue", TOKEN_KEYWORD_CONTINUE },
	{ "true", TOKEN_KEYWORD_TRUE },			{ "false", TOKEN_KEYWORD_FALSE },
	{ "s8", TOKEN_KEYWORD_S8 },				{ "u8", TOKEN_KEYWORD_U8 },
	{ "s16", TOKEN_KEYWORD_S16 },			{ "u16", TOKEN_KEYWORD_U16 },
	{ "s32", TOKEN_KEYWORD_S32 },			{ "u32", TOKEN_KEYWORD_U32 },
	{ "s64", TOKEN_KEYWORD_S64 },			{ "u64", TOKEN_KEYWORD_U64 },
	{ "int", TOKEN_KEYWORD_INT },			{ "long", TOKEN_KEYWORD_LONG },
	{ "float", TOKEN_KEYWORD_FLOAT },		{ "char", TOKEN_KEYWORD_CHAR },
	{ "f64", TOKEN_KEYWORD_F64 },			{ "rune", TOKEN_KEYWORD_RUNE },
	{ "bool", TOKEN_KEYWORD_BOOL },			{ "void", TOKEN_KEYWORD_VOID },
	{ "string", TOKEN_KEYWORD_STRING },		{ "ptr", TOKEN_KEYWORD_POINTER },
	{ "enum", TOKEN_KEYWORD_ENUM },			{ "struct", TOKEN_KEYWORD_STRUCT },
	{ "union", TOKEN_KEYWORD_UNION },		{ "new", TOKEN_KEYWORD_NEW },
	{ "cast", TOKEN_KEYWORD_CAST },			{ "static", TOKEN_KEYWORD_STATIC },
	{ "no_check", TOKEN_KEYWORD_NOCHECK },	{ "operator", TOKEN_KEYWORD_OPERATOR },
	{ "typeof", TOKEN_KEYWORD_TYPEOF },		{ "sizeof", TOKEN_KEYWORD_SIZEOF },
	{ "membersof", TOKEN_KEYWORD_MEMBERSOF },
	{ "constructor", TOKEN_KEYWORD_CONSTRUCTOR }, { "destructor", TOKEN_KEYWORD_DESCRUCTOR },
};

static bool is_digit(char c) { return c >= '0' && c <= '9'; }
static bool is_identity(char c) {
	return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || is_digit(c);
}

Lexer::Lexer(Interpret* interpret, const string& file_name, const string& code) : code(interpret->keep_code(code)) {
	this->interpret = interpret;
	this->file_name = interpret->keep_string(file_name);
}

Token* Lexer::peek_next_token() {
	return tokens[token_pos];
}

//After the last token it keeps returning EOF, so the parser never gets NULL
Token* Lexer::peek_token(int index) {
	size_t wanted = (size_t)token_pos + index;
	return wanted < tokens.size() ? tokens[wanted] : tokens.back();
}

void Lexer::eat_token() {
	if (token_pos + 1 < (int)tokens.size()) token_pos++;
}

char Lexer::peek(int i) {
	return pos + i < code.size() ? code[pos + i] : '\0';
}

void Lexer::eat_character() {
	if (pos >= code.size()) return;
	if (code[pos] == '\n') {
		row++;
		col = 0;
	}
	pos++;
	col++;
}

bool Lexer::eat_if(char c) {
	if (peek() != c) return false;
	eat_character();
	return true;
}

Token* Lexer::new_token() {
	Token* token = interpret->arena.make<Token>();
	token->file_name = file_name;
	token->row = row;
	token->column = col;
	token->code = &code;
	token->position = pos;
	return token;
}

void Lexer::eat_white_and_comments() {
	while (pos < code.size()) {
		char c = peek();
		if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
			eat_character();
		}
		else if (c == '/' && peek(1) == '/') {
			while (pos < code.size() && peek() != '\n') eat_character();
		}
		else if (c == '/' && peek(1) == '*') {
			Token* start = new_token();
			while (pos < code.size() && !(peek() == '*' && peek(1) == '/')) eat_character();
			if (pos >= code.size()) interpret->fail(start, "Comment is not closed, expected '*/'");
			eat_character();
			eat_character();
		}
		else break;
	}
}

void Lexer::lex_number(Token* token) {
	token->type = TOKEN_NUMBER;

	if (peek() == '0' && (peek(1) == 'x' || peek(1) == 'X')) {
		eat_character();
		eat_character();
		while (isxdigit((unsigned char)peek())) {
			token->value += peek();
			eat_character();
		}
		if (token->value.empty() || token->value.size() > 16) interpret->fail(token, "Invalid hexadecimal number");
		token->number_flags = TOKEN_NUMBER_FLAG_INT | TOKEN_NUMBER_FLAG_HEX;
		token->number_value_i = (long long)strtoull(token->value.c_str(), NULL, 16);
	}
	else if (peek() == '0' && (peek(1) == 'b' || peek(1) == 'B')) {
		eat_character();
		eat_character();
		while (peek() == '0' || peek() == '1') {
			token->value += peek();
			eat_character();
		}
		if (token->value.empty() || token->value.size() > 64) interpret->fail(token, "Invalid binary number");
		token->number_flags = TOKEN_NUMBER_FLAG_INT;
		token->number_value_i = (long long)strtoull(token->value.c_str(), NULL, 2);
	}
	else {
		bool has_dot = false;
		//two dots are the range operator, not a decimal point
		while (is_digit(peek()) || (peek() == '.' && peek(1) != '.' && !has_dot)) {
			if (peek() == '.') has_dot = true;
			token->value += peek();
			eat_character();
		}

		if (has_dot) {
			token->number_flags = TOKEN_NUMBER_FLAG_FLOAT;
			//strtod has wrong rounding when the number is exactly between two others
			const char* text = token->value.c_str();
			if (from_chars(text, text + token->value.size(), token->number_value_f).ec != errc()) token->number_value_f = strtod(text, NULL); //too big or too small
		}
		else {
			errno = 0;
			token->number_flags = TOKEN_NUMBER_FLAG_INT;
			token->number_value_i = (long long)strtoull(token->value.c_str(), NULL, 10);
			if (errno == ERANGE) interpret->fail(token, "Number '%s' is too big", token->value.c_str());
		}
	}

	if (peek() == 'l') eat_character(); //10l
	if (is_identity(peek())) interpret->fail(token, "Unknown number modifier '%c'", peek());
}

void Lexer::lex_string(Token* token) {
	token->type = TOKEN_STRING;
	eat_character(); //eat "

	while (peek() != '"') {
		if (pos >= code.size()) interpret->fail(token, "String is not closed, expected '\"'");

		char c = peek();
		eat_character();
		if (c != '\\') {
			token->value += c;
			continue;
		}

		token->value += lex_escape(token);
	}

	eat_character(); //eat "
}

char Lexer::lex_escape(Token* token) {
	char escaped = peek();
	eat_character();
	switch (escaped) {
	case 'n':	return '\n';
	case 't':	return '\t';
	case 'r':	return '\r';
	case '0':	return '\0';
	case '"':
	case '\'':
	case '\\':	return escaped;
	}
	interpret->fail(token, "Unknown escape sequence '\\%c'", escaped);
}

//Next is '{' and before it #text or #text name
bool Lexer::is_text_block() {
	size_t count = tokens.size() - 1; //the last one is the new token
	auto is_start = [&](size_t end) { return end >= 2 && tokens[end - 2]->type == TOKEN_DIRECTIVE && tokens[end - 1]->type == TOKEN_IDENT && tokens[end - 1]->value == "text"; };
	return is_start(count) || (count > 0 && tokens[count - 1]->type == TOKEN_IDENT && is_start(count - 1));
}

static bool is_blank(const string& line) { return line.find_first_not_of(" \t") == string::npos; }

//Everything to the matching '}' is text exactly as it is, only without the same indentation of all lines and without empty line behind '{' and before '}'
void Lexer::lex_text_block(Token* token) {
	token->type = TOKEN_STRING;
	eat_character(); //eat {

	vector<string> lines(1);
	int depth = 0;
	while (depth > 0 || peek() != '}') {
		if (pos >= code.size()) {
			token->length = 1;
			interpret->fail(token, "Text is not closed, expected '}'");
		}
		char c = peek();
		if (c == '{') depth++;
		else if (c == '}') depth--;
		if (c == '\n') {
			if (!lines.back().empty() && lines.back().back() == '\r') lines.back().pop_back();
			lines.push_back("");
		}
		else lines.back() += c;
		eat_character();
	}
	eat_character(); //eat }

	string indentation;
	bool is_first = true;
	for (size_t i = 1; i < lines.size(); i++) {
		if (is_blank(lines[i])) continue;
		if (is_first) indentation = lines[i].substr(0, lines[i].find_first_not_of(" \t"));
		is_first = false;
		size_t same = 0;
		while (same < indentation.size() && same < lines[i].size() && indentation[same] == lines[i][same]) same++;
		indentation.resize(same);
	}

	for (size_t i = 0; i < lines.size(); i++) {
		string line = is_blank(lines[i]) ? "" : lines[i].substr(i == 0 ? lines[i].find_first_not_of(" \t") : indentation.size());
		if (i == lines.size() - 1) line.resize(line.find_last_not_of(" \t") + 1);
		if (i == 0 && line.empty()) continue;
		token->value += line;
		if (i != lines.size() - 1) token->value += '\n';
	}
}

//'a' is one byte, 'ž' is number in Unicode
void Lexer::lex_char(Token* token) {
	token->type = TOKEN_CHAR;
	eat_character(); //eat '
	char c = peek();
	if (c == '\'' || c == '\n' || c == '\r' || pos >= code.size()) interpret->fail(token, "Expected character between ' and '");
	eat_character();
	unsigned char first = c == '\\' ? lex_escape(token) : c;
	token->number_value_i = first;
	if (first >= 0xC0 && c != '\\') {
		int size = first < 0xE0 ? 2 : first < 0xF0 ? 3 : 4;
		token->number_value_i = first & (0x7F >> size);
		for (int i = 1; i < size && (peek() & 0xC0) == 0x80; i++) {
			token->number_value_i = token->number_value_i << 6 | (peek() & 63);
			eat_character();
		}
	}
	if (!eat_if('\'')) interpret->fail(token, "Only one character can be between ' and ', use \"text\" for more");
}

void Lexer::lex_word(Token* token) {
	while (is_identity(peek())) {
		token->value += peek();
		eat_character();
	}

	auto keyword = keywords.find(token->value);
	token->type = keyword != keywords.end() ? keyword->second : TOKEN_IDENT;
}

int Lexer::lex_symbol(Token* token) {
	char c = peek();
	eat_character();

	switch (c) {
	case '+':
		if (eat_if('+')) return TOKEN_INCREMENT;
		if (eat_if('=')) return TOKEN_INCREMENT_ASIGN;
		return TOKEN_PLUS;
	case '-':
		if (eat_if('>')) return TOKEN_RETURNTYPE;
		if (eat_if('-')) return TOKEN_DECREMENT;
		if (eat_if('=')) return TOKEN_DECREMENT_ASIGN;
		return TOKEN_MINUS;
	case '*': return eat_if('=') ? TOKEN_MUL_ASING : TOKEN_MUL;
	case '/': return eat_if('=') ? TOKEN_DIV_ASING : TOKEN_DIV;
	case '.':
		if (!eat_if('.')) return TOKEN_DOT;
		return eat_if('.') ? TOKEN_MANY : TOKEN_RANGE;
	case '%': return eat_if('=') ? TOKEN_MOD_ASING : TOKEN_MOD;
	case '^': return eat_if('=') ? TOKEN_BXOR_ASING : TOKEN_BXOR;
	case '&': if (eat_if('&')) return TOKEN_AND; return eat_if('=') ? TOKEN_BAND_ASING : TOKEN_BAND;
	case '|': if (eat_if('|')) return TOKEN_OR; return eat_if('=') ? TOKEN_BOR_ASING : TOKEN_BOR;
	case '!': return eat_if('=') ? TOKEN_NOTEQUAL : TOKEN_EXCLAMATION;
	case '=': return eat_if('=') ? TOKEN_EQUAL : TOKEN_ASING;
	case '>': if (eat_if('>')) return eat_if('=') ? TOKEN_SHIFT_RIGHT_ASING : TOKEN_SHIFT_RIGHT; return eat_if('=') ? TOKEN_MOREEQUAL : TOKEN_MORE;
	case '<': if (eat_if('<')) return eat_if('=') ? TOKEN_SHIFT_LEFT_ASING : TOKEN_SHIFT_LEFT; return eat_if('=') ? TOKEN_LESSEQUAL : TOKEN_LESS;
	case '#': case '~': case ',': case '(': case ')': case '[': case ']':
	case '{': case '}': case ';': case ':': case '?': case '$': case '@':
		return c;
	}

	string letter(1, c); //in UTF-8 it can have more bytes
	while ((peek() & 0xC0) == 0x80) { letter += peek(); eat_character(); }
	token->length = letter.size();
	interpret->fail(token, "Unexpected character '%s'", letter.c_str());
}

void Lexer::lex() {
	//skip UTF-8 BOM
	if (code.compare(0, 3, "\xEF\xBB\xBF") == 0) pos = 3;

	while (true) {
		eat_white_and_comments();

		Token* token = new_token();
		tokens.push_back(token);

		if (pos >= code.size()) {
			token->type = TOKEN_EOF;
			return;
		}

		char c = peek();
		if (c == '"') lex_string(token);
		else if (c == '\'') lex_char(token);
		else if (c == '{' && is_text_block()) lex_text_block(token);
		else if (is_digit(c)) lex_number(token);
		else if (is_identity(c)) lex_word(token);
		else token->type = lex_symbol(token);
		token->length = pos - token->position;
	}
}
