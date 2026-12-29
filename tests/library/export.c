//Uses export.so made from export.pyr, on Linux it's compiled with export.h next to it
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>
#include "export.h"

static jmp_buf place;
static void on_error(int number) { (void)number; longjmp(place, 1); }

//Error in the library ends the whole program, its text is tested in tests/errors
static void end_by(int64_t (*procedure)(int64_t)) {
	int code = 0;
	if (fork() == 0) { close(1); procedure(7); _exit(0); }
	wait(&code);
	printf("ended by %d\n", WIFEXITED(code) ? WEXITSTATUS(code) : -1);
}

static void check(const char* name, bool is_right) { if (!is_right) printf("wrong %s\n", name); }

int main(void) {
	setvbuf(stdout, NULL, _IONBF, 0);	//both print to the same place
	signal(SIGSEGV, on_error);			//library must leave it to us
	printf("%.2f\n", area(3.0, 4.5));

	char* text = greet("C");
	printf("%s\n", text);
	export_free(text);

	int64_t values[] = { 1, 2, 39 };
	printf("%d %d\n", (int)sum_all(values, 3), (int)sum_all(NULL, 0));
	int32_t small[] = { 5, -6 };
	double_all(small, 2, 7);
	printf("%d %d\n", small[0], small[1]);

	int64_t count = 0;
	int64_t* made = numbers(5, &count);
	printf("%d: %d %d\n", (int)count, (int)made[2], (int)made[4]);
	export_free(made);
	export_free(numbers(3, NULL));

	printf("%.2f\n", many(-3, 1.5f, 65535, 2.25, -100000, 0.5f, true, 2, "text", (const uint8_t*)"abc", 3, 9.125));
	printf("%.2f\n", many_numbers(-1, 1LL << 40, 200, -5, 0.5, 7, -8, 9, true, 0.25f, -11));
	check("enum", next_color(0) == 1);

	Point point = { 0 };
	point.x = 2.0;
	check("pointer", move(&point, 0.5) == &point);
	printf("%.2f %d\n", point.x, point.class_[2]);

	for (int i = 0; i < 100000; i++) export_free(prepared_text());
	text = collected(5000);
	printf("%s\n", text);
	export_free(text);
	printf("%d\n", (int)in_threads());
	check("bool", from_part());

	volatile int* nothing = NULL;
	if (setjmp(place) == 0) *nothing = 1;
	else printf("our error is ours\n");
	printf("%d\n", (int)count_calls());
	end_by(fail_now);
	end_by(overflow);
	return 0;
}
