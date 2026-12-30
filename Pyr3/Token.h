#pragma once

#include "Headers.h"

const int TOKEN_KEYWORD_IDENT		= 1000;
const int TOKEN_KEYWORD_TRUE		= 10001;
const int TOKEN_KEYWORD_FALSE		= 10002;
const int TOKEN_KEYWORD_IF			= 10003;
const int TOKEN_KEYWORD_ELSE		= 10004;
const int TOKEN_KEYWORD_FOR			= 10005;
const int TOKEN_KEYWORD_STRING		= 10007;
const int TOKEN_KEYWORD_NEW			= 10008;
const int TOKEN_KEYWORD_FLOAT		= 10009;
const int TOKEN_KEYWORD_CHAR		= 10030;
const int TOKEN_KEYWORD_LONG		= 10010;
const int TOKEN_KEYWORD_RETURN		= 10011;
const int TOKEN_KEYWORD_ENUM		= 10012;
const int TOKEN_KEYWORD_STRUCT		= 10013;
const int TOKEN_KEYWORD_DEFER		= 10014;
const int TOKEN_KEYWORD_CONSTRUCTOR = 10015;
const int TOKEN_KEYWORD_DESCRUCTOR	= 10016;
const int TOKEN_KEYWORD_S16			= 10018;
const int TOKEN_KEYWORD_S32			= 10019;
const int TOKEN_KEYWORD_S64			= 10020;
const int TOKEN_KEYWORD_U16			= 10021;
const int TOKEN_KEYWORD_U32			= 10022;
const int TOKEN_KEYWORD_U64			= 10023;
const int TOKEN_KEYWORD_S8			= 10024;
const int TOKEN_KEYWORD_U8			= 10025;
const int TOKEN_KEYWORD_POINTER		= 10026;
const int TOKEN_KEYWORD_CAST		= 10027;
const int TOKEN_KEYWORD_STATIC		= 10028;
const int TOKEN_KEYWORD_NOCHECK		= 10029;
const int TOKEN_KEYWORD_WHILE		= 10031;
const int TOKEN_KEYWORD_OPERATOR	= 10032;
const int TOKEN_KEYWORD_BOOL		= 10033;
const int TOKEN_KEYWORD_INT			= 10034;
const int TOKEN_KEYWORD_TYPEOF		= 10035;
const int TOKEN_KEYWORD_SIZEOF		= 10036;
const int TOKEN_KEYWORD_UNION		= 10037;
const int TOKEN_KEYWORD_VOID		= 10038;
const int TOKEN_KEYWORD_BREAK		= 10039;
const int TOKEN_KEYWORD_CONTINUE	= 10040;
const int TOKEN_KEYWORD_F64			= 10041;
const int TOKEN_KEYWORD_SWITCH		= 10042;
const int TOKEN_KEYWORD_CASE		= 10043;
const int TOKEN_KEYWORD_MEMBERSOF	= 10044;
const int TOKEN_KEYWORD_RUNE		= 10045;

const int TOKEN_DIRECTIVE			= '#';
const int TOKEN_PLUS				= '+';
const int TOKEN_MINUS				= '-';
const int TOKEN_MUL					= '*';
const int TOKEN_DIV					= '/';
const int TOKEN_LPARENTHESE			= '(';
const int TOKEN_RPARENTHESE			= ')';
const int TOKEN_LBRACKET			= '[';
const int TOKEN_RBRACKET			= ']';
const int TOKEN_LBLOCK				= '{';
const int TOKEN_RBLOCK				= '}';
const int TOKEN_MORE				= '>';
const int TOKEN_LESS				= '<';
const int TOKEN_COLON				= ':';
const int TOKEN_DOT					= '.';
const int TOKEN_COMMA				= ',';
const int TOKEN_SEMICOLON			= ';';
const int TOKEN_ASING				= '=';
const int TOKEN_EXCLAMATION			= '!';
const int TOKEN_QUESTIONMARK		= '?';
const int TOKEN_BAND				= '&';
const int TOKEN_BOR					= '|';
const int TOKEN_DOLAR				= '$';
const int TOKEN_MOD					= '%';
const int TOKEN_BXOR				= '^';
const int TOKEN_BNOT				= '~';

const int TOKEN_EOF					= -1;
const int TOKEN_NOP					= -2;

const int TOKEN_DIV_ASING			= 703;	///=
const int TOKEN_MUL_ASING			= 702;	//*=
const int TOKEN_MOD_ASING			= 704;	//%=
const int TOKEN_BAND_ASING			= 705;	//&=
const int TOKEN_BOR_ASING			= 706;	//|=
const int TOKEN_BXOR_ASING			= 707;	//^=
const int TOKEN_SHIFT_LEFT_ASING	= 708;	//<<=
const int TOKEN_SHIFT_RIGHT_ASING	= 709;	//>>=
const int TOKEN_INCREMENT			= 100;	//++
const int TOKEN_INCREMENT_ASIGN		= 700;	//+=
const int TOKEN_DECREMENT			= 101;	//--
const int TOKEN_DECREMENT_ASIGN		= 701;	//-=
const int TOKEN_RETURNTYPE			= 102;	//->
const int TOKEN_EQUAL				= 104;	//==
const int TOKEN_NOTEQUAL			= 105;	//!=
const int TOKEN_AND					= 106;	//&&
const int TOKEN_OR					= 107;	//||
const int TOKEN_RANGE				= 108;	//..
const int TOKEN_MOREEQUAL			= 109;	//>=
const int TOKEN_LESSEQUAL			= 110;	//<=
const int TOKEN_EMPTY_INDEX			= 111;	//[]
const int OPERATOR_FOR				= 112;	//only for operator for, AST_FOR_FLAG_ADDRESS and AST_FOR_FLAG_REVERSED are added to it
const int OPERATOR_INDEX_SET		= 116;	//only for operator []=
const int OPERATOR_FREE				= 117;	//only for operator free
const int OPERATOR_COPY				= 118;	//only for operator =
const int OPERATOR_INDEX_PLACE		= 119;	//only for operator [] *
const int TOKEN_SHIFT_LEFT			= 112;	//<<
const int TOKEN_SHIFT_RIGHT			= 113;	//>>
const int TOKEN_MANY				= 114;	//...

const int TOKEN_NUMBER				= 200;
const int TOKEN_KEYWORD				= 300;
const int TOKEN_IDENT				= 400;
const int TOKEN_STRING				= 500;
const int TOKEN_CHAR				= 501;	//'a'

const int TOKEN_NUMBER_FLAG_INT		= 0x1;
const int TOKEN_NUMBER_FLAG_LONG	= 0x2;
const int TOKEN_NUMBER_FLAG_HEX		= 0x4;
const int TOKEN_NUMBER_FLAG_FLOAT	= 0x8;

struct Token
{
	const char* file_name = "";
	string value;
	const string* code = NULL;	//whole file, position and length are place of the token in it
	size_t position = 0;
	size_t length = 0;
	int row = 0;
	int column = 0;

	int type = 0;

	long long number_value_i = 0;
	double number_value_f = 0;

	int number_flags = 0;
};

string token_to_string(int type);
