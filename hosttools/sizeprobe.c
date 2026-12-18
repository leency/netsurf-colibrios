/* Print sizeofs of the structs that allocate on the select path, so the
 * selperf size histogram can be read as call sites. Throwaway. */
#include <stdio.h>
#include <libcss/libcss.h>
#include "stylesheet.h"
#include "select/select.h"
#include "select/arena.h"
#include "select/computed.h"
#include "customprop.h"

int main(void)
{
	printf("css_pending_decl      %u\n", (unsigned) sizeof(css_pending_decl));
	printf("css_select_results    %u\n", (unsigned) sizeof(css_select_results));
	printf("revert_data           %u\n", (unsigned) sizeof(struct revert_data));
	printf("css_computed_style    %u\n", (unsigned) sizeof(css_computed_style));
	printf("css_select_state      %u\n", (unsigned) sizeof(css_select_state));
	printf("css_custom_env        %u\n", (unsigned) sizeof(css_custom_env));
	printf("css_node_data         %u\n", (unsigned) sizeof(struct css_node_data));
	printf("css_custom_entry      %u\n", (unsigned) sizeof(css_custom_entry));
	return 0;
}
