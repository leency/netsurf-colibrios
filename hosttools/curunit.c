#include <stdio.h>
#include <string.h>
#include "select/computed.h"
#include "select/propset.h"
#include "select/propget.h"
int main(void) {
	css_computed_style s;
	lwc_string **u = NULL;

	memset(&s, 0, sizeof(s));
	set_cursor(&s, 0x20, NULL);
	printf("get=0x%02x bits17=0x%08x\n", get_cursor(&s, &u), s.i.bits[17]);
	return 0;
}
