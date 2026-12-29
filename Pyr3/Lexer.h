#pragma once

#include "Headers.h"
#include "Token.h"
#include "Interpret.h"

class Lexer {
private:
	Interpret* interpret;
	const char* file_name;
	const string& code;
	vector<Token*> tokens;

	size_t pos = 0;
	int token_pos = 0;
	int row = 1;
	int col = 1;

	char peek(int i = 0);
	void eat_character();
	bool eat_if(char c);
	void eat_white_and_comments();

	Token* new_token();
	void lex_number(Token* token);
	void lex_string(Token* token);
	void lex_char(Token* token);
	char lex_escape(Token* token);	//letter behind backslash
	bool is_text_block();
	void lex_text_block(Token* token);
	void lex_word(Token* token);
	int lex_symbol(Token* token);

public:
	Lexer(Interpret* interpret, const string& file_name, const string& code);
	void lex();

	size_t token_count() { return tokens.size(); }
	Token* peek_next_token();
	Token* peek_token(int index = 1);
	void eat_token();
};
