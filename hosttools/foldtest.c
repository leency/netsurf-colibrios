#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "content/handlers/css/customprops.h"
static void t(const char *s){size_t n=0;char*r=nscss_fold_calc(s,strlen(s),&n);printf("%-52s -> %s\n",s,r?r:"(unchanged)");free(r);}
int main(void){
	t("a{--tw-translate-y:calc(calc(1 / 2 * 100%) * -1)}");
	t("a{width:calc(calc(1 / 2 * 100%) * -1)}");
	t("a{width:calc(1 / 2 * 100%)}");
	t("a{width:calc(100% * -1)}");
	return 0;
}
