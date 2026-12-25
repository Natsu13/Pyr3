#include "Token.h"

string token_to_string(int type) {
	switch (type) {
	case TOKEN_KEYWORD_POINTER:		return "ptr";
	case TOKEN_KEYWORD_TRUE:		return "true";
	case TOKEN_KEYWORD_FALSE:		return "false";
	case TOKEN_KEYWORD_IF:			return "if";
	case TOKEN_KEYWORD_ELSE:		return "else";
	case TOKEN_KEYWORD_FOR:			return "for";
	case TOKEN_KEYWORD_WHILE:		return "while";
	case TOKEN_KEYWORD_STRING:		return "string";
	case TOKEN_KEYWORD_NEW:			return "new";
	case TOKEN_KEYWORD_FLOAT:		return "float";
	case TOKEN_KEYWORD_F64:			return "f64";
	case TOKEN_KEYWORD_CHAR:		return "char";
	case TOKEN_KEYWORD_BOOL:		return "bool";
	case TOKEN_KEYWORD_VOID:		return "void";
	case TOKEN_KEYWORD_LONG:		return "long";
	case TOKEN_KEYWORD_INT:			return "int";
	case TOKEN_KEYWORD_RETURN:		return "return";
	case TOKEN_KEYWORD_SWITCH:		return "switch";
	case TOKEN_KEYWORD_CASE:		return "case";
	case TOKEN_KEYWORD_BREAK:		return "break";
	case TOKEN_KEYWORD_CONTINUE:	return "continue";
	case TOKEN_KEYWORD_ENUM:		return "enum";
	case TOKEN_KEYWORD_STRUCT:		return "struct";
	case TOKEN_KEYWORD_UNION:		return "union";
	case TOKEN_KEYWORD_DEFER:		return "defer";
	case TOKEN_KEYWORD_CONSTRUCTOR:	return "constructor";
	case TOKEN_KEYWORD_DESCRUCTOR:	return "destructor";
	case TOKEN_KEYWORD_CAST:		return "cast";
	case TOKEN_KEYWORD_STATIC:		return "static";
	case TOKEN_KEYWORD_NOCHECK:		return "no_check";
	case TOKEN_KEYWORD_OPERATOR:	return "operator";
	case TOKEN_KEYWORD_TYPEOF:		return "typeof";
	case TOKEN_KEYWORD_SIZEOF:		return "sizeof";
	case TOKEN_KEYWORD_S8:			return "s8";
	case TOKEN_KEYWORD_S16:			return "s16";
	case TOKEN_KEYWORD_S32:			return "s32";
	case TOKEN_KEYWORD_S64:			return "s64";
	case TOKEN_KEYWORD_U8:			return "u8";
	case TOKEN_KEYWORD_U16:			return "u16";
	case TOKEN_KEYWORD_U32:			return "u32";
	case TOKEN_KEYWORD_U64:			return "u64";
	case TOKEN_DIV_ASING:			return "/=";
	case TOKEN_MUL_ASING:			return "*=";
	case TOKEN_MOD_ASING:			return "%=";
	case TOKEN_BAND_ASING:			return "&=";
	case TOKEN_BOR_ASING:			return "|=";
	case TOKEN_BXOR_ASING:			return "^=";
	case TOKEN_SHIFT_LEFT_ASING:	return "<<=";
	case TOKEN_SHIFT_RIGHT_ASING:	return ">>=";
	case TOKEN_CHAR:				return "character";
	case TOKEN_INCREMENT:			return "++";
	case TOKEN_INCREMENT_ASIGN:		return "+=";
	case TOKEN_DECREMENT:			return "--";
	case TOKEN_DECREMENT_ASIGN:		return "-=";
	case TOKEN_RETURNTYPE:			return "->";
	case TOKEN_EQUAL:				return "==";
	case TOKEN_NOTEQUAL:			return "!=";
	case TOKEN_AND:					return "&&";
	case TOKEN_OR:					return "||";
	case TOKEN_RANGE:				return "..";
	case TOKEN_MANY:				return "...";
	case TOKEN_MOREEQUAL:			return ">=";
	case TOKEN_LESSEQUAL:			return "<=";
	case TOKEN_EMPTY_INDEX:			return "[]";
	case TOKEN_SHIFT_LEFT:			return "<<";
	case TOKEN_SHIFT_RIGHT:			return ">>";
	case TOKEN_NUMBER:				return "number";
	case TOKEN_IDENT:				return "identifier";
	case TOKEN_STRING:				return "string literal";
	case TOKEN_EOF:					return "end of file";
	}

	if (type > ' ' && type < 127) return string(1, (char)type);
	return "token " + to_string(type);
}
