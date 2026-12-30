//Uses export.dll made from export.pyr through export.lib, started by tests\msvc.ps1
#include <cstdio>
#include <cstring>
#include "export.h"

int main() {
	printf("%.2f\n", area(3.0, 4.5));
	char* text = greet("C++");
	printf("%d %d\n", strstr(text, "C++") != NULL, (int)strlen(text));
	export_free(text);
	int64_t values[] = { 1, 2, 39 };
	printf("%d\n", (int)sum_all(values, 3));
	Point point = {};
	point.x = 2.0;
	printf("%d %.2f\n", move(&point, 0.5) == &point, point.x);
	double (*by_address)(double, double) = area;	//address of procedure from other library
	printf("%.2f\n", by_address(2.0, 2.0));
	return 0;
}
