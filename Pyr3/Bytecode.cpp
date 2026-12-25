#include "Bytecode.h"

const char* InstructionNames[] = {
#define X(NAME) #NAME,
	INSTRUCTIONS(X)
#undef X
#define X(NAME, KIND) #NAME "_" #KIND,
#define K(KIND) TYPED_INSTRUCTIONS(X, KIND)
	KINDS(K)
#undef K
#undef X
};
