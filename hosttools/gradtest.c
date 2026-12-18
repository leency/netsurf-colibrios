/* Host harness: run the var() resolver and then the linear-gradient()
 * rewrite over a snippet, printing the text after each step.
 *
 * Exists because netflix.com's free-trial banner
 * (`background: var(--offer, linear-gradient(90deg, var(--X,#5c32bf) 0%, ...))`)
 * renders with the UA button grey instead of its gradient.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

char *nscss_resolve_custom_properties(const char *s, size_t l, size_t *o);
char *nscss_rewrite_gradients(const char *s, size_t l, size_t *o);

static char *readall(const char *p, size_t *len)
{
	FILE *f = fopen(p, "rb");
	long sz;
	char *b;

	if (f == NULL)
		return NULL;
	fseek(f, 0, SEEK_END);
	sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	b = malloc(sz + 1);
	if (b == NULL) {
		fclose(f);
		return NULL;
	}
	if (fread(b, 1, sz, f) != (size_t) sz) {
		fclose(f);
		free(b);
		return NULL;
	}
	b[sz] = '\0';
	fclose(f);
	*len = sz;
	return b;
}

int main(int argc, char **argv)
{
	size_t len = 0, out = 0;
	char *src, *r;

	if (argc < 2) {
		fprintf(stderr, "usage: gradtest <file.css>\n");
		return 1;
	}
	src = readall(argv[1], &len);
	if (src == NULL) {
		fprintf(stderr, "cannot read %s\n", argv[1]);
		return 1;
	}

	printf("=== input (%u bytes)\n%s\n", (unsigned) len, src);

	r = nscss_resolve_custom_properties(src, len, &out);
	if (r != NULL) {
		free(src);
		src = r;
		len = out;
		printf("=== after custom_props (%u bytes)\n%s\n",
				(unsigned) len, src);
	} else {
		printf("=== after custom_props: UNCHANGED\n");
	}

	out = 0;
	r = nscss_rewrite_gradients(src, len, &out);
	if (r != NULL) {
		free(src);
		src = r;
		len = out;
		printf("=== after gradients (%u bytes)\n%s\n",
				(unsigned) len, src);
	} else {
		printf("=== after gradients: UNCHANGED (gradient not rewritten)\n");
	}

	free(src);
	return 0;
}

/* talloc stub: the rewrite pass never allocates from a pool. */
void *_talloc_zero(const void *ctx, size_t size, const char *name)
{
	(void) ctx; (void) name;
	return calloc(1, size);
}

void *_talloc_array(const void *ctx, size_t el_size, unsigned count,
		const char *name)
{
	(void) ctx; (void) name;
	return calloc(count, el_size);
}
