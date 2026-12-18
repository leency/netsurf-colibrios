/* Host harness for the multipart/form-data encoder (nsk_multipart.c).
 *
 * The encoder measures the body in one pass and fills the buffer it sized in
 * a second, so the only bug it can really have is the two passes disagreeing
 * -- which on the device is a heap overflow, i.e. a fault somewhere else
 * entirely, minutes later.  This holds them to each other directly: for every
 * case it compares what nsk_mp_size() reserved with what nsk_mp_build()
 * actually wrote, then reads the body back and checks the parts against what
 * went in.
 *
 * Build: sh hosttools/build-mptest.sh
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "content/fetch.h"
#include "content/fetchers/nsk_multipart.h"

static int failures;
static int checks;

#define CHECK(cond, ...)						\
	do {								\
		checks++;						\
		if (!(cond)) {						\
			failures++;					\
			printf("  FAIL: ");				\
			printf(__VA_ARGS__);				\
			printf("\n");					\
		}							\
	} while (0)

/* ---- fixtures --------------------------------------------------------- */

static struct fetch_multipart_data *
part_new(const char *name, const char *value, const char *rawfile)
{
	struct fetch_multipart_data *p = calloc(1, sizeof(*p));

	p->name = strdup(name);
	p->value = strdup(value);
	p->file = (rawfile != NULL);
	p->rawfile = (rawfile != NULL) ? strdup(rawfile) : NULL;

	return p;
}

/* Append to a list built head-first. */
static void part_add(struct fetch_multipart_data **head,
		     struct fetch_multipart_data *p)
{
	while (*head != NULL) {
		head = &(*head)->next;
	}
	*head = p;
}

static void parts_free(struct fetch_multipart_data *p)
{
	while (p != NULL) {
		struct fetch_multipart_data *next = p->next;

		free(p->name);
		free(p->value);
		free(p->rawfile);
		free(p);
		p = next;
	}
}

/* Write `len` bytes covering the whole 0..255 range, so a body that mangles
 * high bytes or stops at a NUL shows up as a length mismatch. */
static void write_binary_file(const char *path, size_t len)
{
	FILE *fp = fopen(path, "wb");
	size_t i;

	for (i = 0; i < len; i++) {
		fputc((int)(i % 256), fp);
	}
	fclose(fp);
}

/* ---- the check --------------------------------------------------------- */

/* What the encoder does to a name before quoting it. */
static const char *header_safe(const char *s)
{
	static char out[256];
	size_t n = 0;

	for (; s != NULL && *s != '\0' && n < sizeof(out) - 1; s++) {
		if (*s == '"' || *s == '\r' || *s == '\n') {
			continue;
		}
		out[n++] = *s;
	}
	out[n] = '\0';

	return out;
}

/* Everything after the last separator. */
static const char *leaf_of(const char *path)
{
	const char *leaf = path;
	const char *p;

	for (p = path; p != NULL && *p != '\0'; p++) {
		if (*p == '/' || *p == '\\') {
			leaf = p + 1;
		}
	}
	return leaf != NULL ? leaf : "";
}

/*
 * Encode, then verify:
 *  - the fill pass stayed inside what the sizing pass reserved
 *  - the body ends with the closing delimiter, so out_len is not short
 *  - every part appears with its headers
 *  - a file part carries the file's bytes verbatim, NULs and all
 */
static void run(const char *label, struct fetch_multipart_data *parts,
		const char *file_path, size_t file_len)
{
	char boundary[80];
	size_t len = 0;
	size_t reserved;
	char *body;
	char tail[128];
	const struct fetch_multipart_data *p;

	printf("%s\n", label);

	body = nsk_mp_build(parts, boundary, &len);
	CHECK(body != NULL, "encoder returned NULL");
	if (body == NULL) {
		return;
	}

	/* The invariant that matters: the fill pass must not have written
	 * more than the sizing pass asked malloc() for. */
	reserved = nsk_mp_size(parts, strlen(boundary));
	CHECK(len <= reserved,
	      "HEAP OVERFLOW: wrote %u bytes into a %u byte buffer",
	      (unsigned)len, (unsigned)reserved);
	CHECK(reserved - len < 64,
	      "sizing is loose: reserved %u for %u bytes",
	      (unsigned)reserved, (unsigned)len);

	CHECK(len > 0, "empty body");

	snprintf(tail, sizeof(tail), "--%s--\r\n", boundary);
	CHECK(len >= strlen(tail) &&
	      memcmp(body + len - strlen(tail), tail, strlen(tail)) == 0,
	      "body does not end with the closing delimiter "
	      "(len=%u)", (unsigned)len);

	for (p = parts; p != NULL; p = p->next) {
		char want[256];
		size_t wl;
		size_t i;
		int found = 0;

		if (p->file) {
			char nm[256];

			snprintf(nm, sizeof(nm), "%s", header_safe(p->name));
			snprintf(want, sizeof(want),
				 "Content-Disposition: form-data; name=\"%s\";"
				 " filename=\"%s\"\r\n", nm,
				 header_safe(leaf_of(p->value[0] != '\0' ?
						     p->value : p->rawfile)));
		} else {
			char nm[256];

			snprintf(nm, sizeof(nm), "%s", header_safe(p->name));
			snprintf(want, sizeof(want),
				 "Content-Disposition: form-data; name=\"%s\""
				 "\r\n\r\n%s\r\n", nm, p->value);
		}
		wl = strlen(want);

		for (i = 0; i + wl <= len; i++) {
			if (memcmp(body + i, want, wl) == 0) {
				found = 1;
				break;
			}
		}
		CHECK(found, "part [%s] not found as encoded: %s",
		      p->name, want);
	}

	/* The file's bytes, exactly. */
	if (file_path != NULL && file_len > 0) {
		unsigned char *want = malloc(file_len);
		FILE *fp = fopen(file_path, "rb");
		size_t i;
		int found = 0;

		fread(want, 1, file_len, fp);
		fclose(fp);

		for (i = 0; i + file_len <= len; i++) {
			if (memcmp(body + i, want, file_len) == 0) {
				found = 1;
				break;
			}
		}
		CHECK(found, "the file's %u bytes are not in the body verbatim",
		      (unsigned)file_len);
		free(want);
	}

	free(body);
}

/* The raw-body mode: one part named NSK_MP_RAW_BODY means the file IS the
 * body, so what comes back must be the file and nothing else -- no headers,
 * no delimiters -- and the empty boundary is what tells the fetcher to leave
 * the page's own Content-Type alone. Getting a stray CRLF or a boundary in
 * here corrupts the upload in a way the server reports only as a 500. */
static void run_raw(const char *label, const char *path, size_t file_len)
{
	char boundary[80];
	size_t len = 0;
	char *body;
	unsigned char *want;
	FILE *fp;
	struct fetch_multipart_data *part = part_new(NSK_MP_RAW_BODY, "", path);

	printf("%s\n", label);

	memset(boundary, 'x', sizeof(boundary));
	body = nsk_mp_build(part, boundary, &len);
	CHECK(body != NULL, "encoder returned NULL");
	if (body == NULL) {
		parts_free(part);
		return;
	}

	CHECK(boundary[0] == '\0',
	      "raw body must report an empty boundary, got [%.20s]", boundary);
	CHECK(len == file_len, "raw body is %u bytes, file is %u",
	      (unsigned)len, (unsigned)file_len);
	CHECK(nsk_mp_size(part, 0) == file_len,
	      "sizing pass says %u for a %u byte file",
	      (unsigned)nsk_mp_size(part, 0), (unsigned)file_len);

	want = malloc(file_len);
	fp = fopen(path, "rb");
	fread(want, 1, file_len, fp);
	fclose(fp);
	CHECK(len == file_len && memcmp(body, want, file_len) == 0,
	      "raw body is not the file verbatim");
	free(want);

	free(body);
	parts_free(part);
}

int main(void)
{
	struct fetch_multipart_data *head = NULL;

	/* 1. values only -- the ordinary AJAX form post. */
	head = NULL;
	part_add(&head, part_new("creation_time", "1770000000", NULL));
	part_add(&head, part_new("form_token", "abc123", NULL));
	run("values only", head, NULL, 0);
	parts_free(head);

	/* 2. one file, binary, every byte value present. */
	write_binary_file("mptest-data.bin", 1024);
	head = NULL;
	part_add(&head, part_new("fileupload", "shot.png", "mptest-data.bin"));
	run("single binary file", head, "mptest-data.bin", 1024);
	parts_free(head);

	/* 3. the phpBB/plupload shape: several values around one file. */
	head = NULL;
	part_add(&head, part_new("form_token", "deadbeef", NULL));
	part_add(&head, part_new("fileupload", "screen shot.png",
				 "mptest-data.bin"));
	part_add(&head, part_new("name", "screen shot.png", NULL));
	run("values + file", head, "mptest-data.bin", 1024);
	parts_free(head);

	/* 4. a quote and a newline in the names, which must be dropped rather
	 * than allowed to break the framing. */
	head = NULL;
	part_add(&head, part_new("na\"me", "va\r\nlue", NULL));
	run("quote/CRLF in name and value", head, NULL, 0);
	parts_free(head);

	/* 5. a file that is not there: an empty part, and the sizing must
	 * still match (this is the case that used to be easiest to get
	 * wrong, because pass one and pass two both ask the filesystem). */
	head = NULL;
	part_add(&head, part_new("fileupload", "gone.png",
				 "mptest-missing.bin"));
	run("missing file", head, NULL, 0);
	parts_free(head);

	/* 6. empty name and empty value. */
	head = NULL;
	part_add(&head, part_new("", "", NULL));
	run("empty name and value", head, NULL, 0);
	parts_free(head);

	/* 7. a file big enough that a sizing slip would land off the end of
	 * the page rather than inside slack. */
	write_binary_file("mptest-big.bin", 300000);
	head = NULL;
	part_add(&head, part_new("fileupload", "big.bin", "mptest-big.bin"));
	run("300 KB file", head, "mptest-big.bin", 300000);
	parts_free(head);

	/* 8. the raw body: compressor.io posts the picked file as-is. */
	run_raw("raw file body (1 KB)", "mptest-data.bin", 1024);
	run_raw("raw file body (300 KB)", "mptest-big.bin", 300000);

	remove("mptest-data.bin");
	remove("mptest-big.bin");

	printf("\n%d checks, %d failures\n", checks, failures);

	return failures != 0;
}
