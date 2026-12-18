// NetSurf web-stability autotest (ColibriOS, SPHINX C--)
//
// Drives the real NetSurf browser over the URL list below. For each URL
// it launches a fresh NetSurf in screenshot mode ("netsurf S <at_shot.png> <url>"),
// which loads the page, saves a full-page PNG and exits. This supervisor then
// checks the outcome:
//     process exited + PNG present  -> OK
//     process exited + PNG absent   -> CRASH   (browser page-faulted)
//     process never exited in time  -> HANG    (killed, next URL)
// The supervisor itself drains the kernel debug board (sysfn 63.2) into
// <OUTDIR>/board.txt (kernel fault dumps, socket-reaper K:SR lines); NetSurf
// itself drops its own trace as <NAME>.log next to that run's screenshot. Per-URL
// results are appended to <OUTDIR>/results.txt, and the browser's own
// end-of-load status line ("Done 4.2s. Download 2.0s, HTML 0.6s, ...") -- which
// NetSurf drops beside each screenshot as <NAME>.sts -- is collected into
// <OUTDIR>/status.txt as "<url> <status line>", one URL per line.
// Screenshots, board log and results all land in OUTDIR.
//
// ---- CONFIGURE THESE FOR YOUR SYSTEM -------------------------------------
#define NETSURF_PATH "/hd0/1/netsurf"      // path to the NetSurf executable
#define OUTDIR       "/hd0/1/test_results" // screenshots + logs (needs space!)
#define BOARD_PATH   "/sys/board"          // ColibriOS debug board app
#define URL_TIMEOUT_CS 12000               // per-URL hard timeout, 1/100 s (120s)
#define POLL_CS        50                  // process poll interval, 1/100 s
// --------------------------------------------------------------------------

#define MEMSIZE 1024*1024

#include "../lib/kolibri.h"
#include "../lib/mem.h"
#include "../lib/strings.h"
#include "../lib/fs.h"
#include "../lib/debug.h"

#include "../lib/obj/console.h"

// ---- THE URL LIST --------------------------------------------------------
// One entry per line, bare host or host/path: "http://" is prepended unless
// the entry already carries a scheme ("https://example.com" works too). The
// list ends at the 0. Blank lines and comments are free -- this is compiled
// in, so editing it means rebuilding autotest (build.bat).
//
// The first block is the pages this port was actually developed against:
// every one of them drove a fix (flex/grid layout, SVG, JS, TLS, fonts). They
// come first so a run that is cut short still covers the known-hard cases,
// and so a regression in one of them shows up in the first minutes rather
// than the last. The rest are grouped by kind, roughly by popularity.
char *at_urls[] = {
	// developed against
	"redhat.com/en",
	"bbc.com",
	"bbc.com/sport",
	"apple.com",
	"habr.com/ru/feed",
	"git.kolibrios.org",
	"kolibrios.org",
	"board.kolibrios.org",
	"builds.kolibrios.org",
	"korrespondent.net",
	"notebookcheck.com",
	"brave.com",
	"freebsd.org",
	"osnews.com",
	"olx.ua",
	"pcworld.com",
	"netflix.com",
	"cnn.com",
	"gitea.com",

	// recently worked on (the sites the last months of fixes came from)
	"tv.apple.com",
	"tomshardware.com",
	"speedtest.net",
	"docs.google.com",
	"maps.google.com",
	"support.google.com",
	"web.telegram.org/k/",
	"deepstatemap.live",
	"ventusky.com",
	"rozetka.com.ua",
	"hotline.ua",
	"sport.rbc.ua",
	"one.com",
	"firefox.com",
	"samsung.com",
	"neocities.org",
	"dockapps.net",
	"mspaintmeme.com",
	"thegoodocs.com",
	"techpowerup.com",
	"worldometers.info",
	"hellomagazine.com",
	"abcnews.go.com",
	"imgur.com",
	"vuejs.org/examples/",
	"webkit.org",
	"acid3.acidtests.org",
	"html5test.com",

	// worked on in September (slots, grid, contenteditable, wasm, CSSOM)
	"music.youtube.com",
	"open.spotify.com",
	"tailwindcss.com",
	"discuss.codemirror.net",
	"meta.com",
	"browserscore.dev",
	"playground.lexical.dev",
	"beautifier.io",
	"hackaday.com",
	"css3test.com",
	"dos.zone",
	"linux.org",
	"vogons.org",
	"cbsnews.com",
	"daily.bandcamp.com",
	"search.brave.com/images",
	"giphy.com",
	"mui.com",
	"phet.colorado.edu",
	"rbc.ua",
	"nakarte.me",

	// top of the web
	"google.com",
	"youtube.com",
	"facebook.com",
	"instagram.com",
	"chatgpt.com",
	"whatsapp.com",
	"reddit.com",
	"wikipedia.org",
	"x.com",
	"tiktok.com",

	// portals and marketplaces
	"amazon.com",
	"microsoft.com",
	"linkedin.com",
	"yahoo.com",
	"bing.com",
	"pinterest.com",
	"ebay.com",
	"walmart.com",

	// media and entertainment
	"twitch.tv",
	"spotify.com",
	"roblox.com",
	"imdb.com",
	"steampowered.com",
	"discord.com",
	"soundcloud.com",
	"vimeo.com",
	"dailymotion.com",
	"9gag.com",

	// developer and vendor sites
	"github.com",
	"stackoverflow.com",
	"stackexchange.com",
	"gitlab.com",
	"sourceforge.net",
	"mozilla.org",
	"adobe.com",
	"oracle.com",
	"ibm.com",
	"intel.com",

	// news
	"nytimes.com",
	"washingtonpost.com",
	"theguardian.com",
	"reuters.com",
	"forbes.com",
	"bloomberg.com",
	"foxnews.com",
	"nbcnews.com",

	// sport and games
	"espn.com",
	"nba.com",
	"mlb.com",
	"uefa.com",
	"nfl.com",
	"bleacherreport.com",
	"goal.com",
	"livescore.com",
	"gamespot.com",
	"ign.com",

	// travel
	"booking.com",
	"airbnb.com",
	"expedia.com",
	"tripadvisor.com",
	"hotels.com",
	"uber.com",
	"delta.com",
	"united.com",
	"southwest.com",
	"marriott.com",

	// finance
	"paypal.com",
	"chase.com",
	"bankofamerica.com",
	"wellsfargo.com",
	"americanexpress.com",
	"capitalone.com",
	"citi.com",
	"fidelity.com",
	"investing.com",
	"xe.com",

	// education and reference
	"w3schools.com",
	"coursera.org",
	"udemy.com",
	"khanacademy.org",
	"duolingo.com",
	"quizlet.com",
	"researchgate.net",
	"mit.edu",
	"sciencedirect.com",
	"wordreference.com",

	// shopping
	"etsy.com",
	"aliexpress.com",
	"alibaba.com",
	"shopify.com",
	"temu.com",
	"shein.com",
	"bestbuy.com",
	"homedepot.com",
	"ikea.com",
	"nike.com",

	// services
	"weather.com",
	"accuweather.com",
	"archive.org",
	"change.org",
	"craigslist.org",
	"indeed.com",
	"glassdoor.com",
	"yelp.com",
	"medium.com",

	0
};
// --------------------------------------------------------------------------

char at_nspath[] = NETSURF_PATH;
char at_outdir[]       = OUTDIR;
char at_board[]   = BOARD_PATH;

char at_param[2600];      // NetSurf command line "S <shot> <url>"
char at_url[300];         // this run's URL, scheme included
char at_shot[300];        // screenshot path
char at_respath[300];     // results.txt path
char at_resumepath[300];  // resume.txt path (progress across reboots)
char at_line[400];        // scratch for a console/log line
char at_procbuf[1024];    // sysfn 9 process info buffer
char at_mi[28];
char at_boardpath[300];   // board.txt path
char at_bbuf[4200];       // board drain buffer (kernel ring is 4K)
char at_statpath[300];    // status.txt path
char at_stspath[300];     // this run's <NAME>.sts path
char at_stsbuf[256];      // the .sts line as NetSurf wrote it

dword at_fpos = 0;        // append offset into results.txt
dword at_bpos = 0;        // append offset into board.txt
dword at_spos = 0;        // append offset into status.txt

// Number of entries in at_urls[] (the list ends at the 0).
dword urls_count()
{
	dword n;
	n = 0;
	while (at_urls[n]) n++;
	return n;
}

// TEMP diagnostic: read one byte from the kernel debug board (sysfn 63.2).
// Returns -1 when the ring is empty. NB: reading CONSUMES the byte, so no
// on-screen BOARD app should run at the same time (it would steal bytes).
:int board_getc()
{
	dword c, avail;
	EAX = 63;
	EBX = 2;
	$int 0x40
	c = EAX;
	avail = EBX;
	if (avail == 0) return -1;
	return c;
}

// Drain everything currently in the kernel debug board ring into
// <OUTDIR>/board.txt (appended; survives netsurf runs and crashes).
void drain_board()
{
	dword cnt;
	int c;
	cnt = 0;
	while (cnt < 4096) {
		c = board_getc();
		if (c < 0) break;
		DSBYTE[#at_bbuf + cnt] = c;
		cnt++;
	}
	if (cnt > 0) {
		WriteFile(at_bpos, cnt, #at_bbuf, #at_boardpath);
		at_bpos += cnt;
	}
}

// zero-pad `n` to 5 digits into `out` (out must hold >=6 bytes).
// NB: C-- has no operator precedence (strict left-to-right), so the '+ '0''
// must come LAST or it would be folded into the division.
void pad5(dword n, dword out)
{
	DSBYTE[out+0] = n/10000%10 + '0';
	DSBYTE[out+1] = n/1000%10 + '0';
	DSBYTE[out+2] = n/100%10 + '0';
	DSBYTE[out+3] = n/10%10 + '0';
	DSBYTE[out+4] = n%10 + '0';
	DSBYTE[out+5] = 0;
}

// Turn a list entry into the file-name half of "00001_bbc.com": the scheme is
// dropped and every character a ColibriOS file name should not carry becomes
// '_' (runs of them collapse, and a trailing one -- from "site.com/" -- goes).
// "https://bbc.com/sport" -> "bbc.com_sport".
void url_slug(dword url, dword out)
{
	dword p, o, c;
	p = strstr(url, "://");
	if (p) p += 3;
	else p = url;
	o = 0;
	while (DSBYTE[p] != 0) && (o < 63) {
		c = DSBYTE[p];
		if (c >= 'A') && (c <= 'Z') c += 32;
		if (c >= 'a') && (c <= 'z') { DSBYTE[out+o] = c; o++; }
		else if (c >= '0') && (c <= '9') { DSBYTE[out+o] = c; o++; }
		else if (c == '.') || (c == '-') { DSBYTE[out+o] = c; o++; }
		else if (o > 0) && (DSBYTE[out+o-1] != '_') { DSBYTE[out+o] = '_'; o++; }
		p++;
	}
	while (o > 0) && (DSBYTE[out+o-1] == '_') o--;
	DSBYTE[out+o] = 0;
}

// Append an asciiz line to results.txt (survives a supervisor crash).
void logw(dword text)
{
	dword n;
	n = strlen(text);
	WriteFile(at_fpos, n, text, #at_respath);
	at_fpos += n;
	debug(text);
}

// Append an asciiz line to status.txt (the per-URL status-bar report).
void statw(dword text)
{
	dword n;
	n = strlen(text);
	WriteFile(at_spos, n, text, #at_statpath);
	at_spos += n;
}

// Collect this run's status line: NetSurf writes the same text its status bar
// ends a load with ("Done 4.2s. Download 2.0s, ...") to <shot>.sts, next to the
// screenshot. Append "<url> <that line>" to status.txt. When the file is absent
// (crash, hang, launch failure) the result word stands in for it, so every URL
// gets exactly one line.
void collect_status(dword base, dword url, dword res)
{
	dword p;
	sprintf(#at_stspath, "%s/%s.sts", #at_outdir, base);
	DSBYTE[#at_stsbuf] = 0;
	if (file_exists(#at_stspath)) {
		for (p = 0; p < 256; p++) DSBYTE[#at_stsbuf + p] = 0;
		ReadFile(0, 255, #at_stsbuf, #at_stspath);
		// NetSurf terminates the line with '\n'; trim it and anything
		// past it so one URL stays on one line here.
		p = #at_stsbuf;
		while (DSBYTE[p] != 0) && (DSBYTE[p] != 10) && (DSBYTE[p] != 13) p++;
		DSBYTE[p] = 0;
	}
	if (DSBYTE[#at_stsbuf] == 0) {
		if (res == 1) sprintf(#at_stsbuf, "CRASH");
		else if (res == 2) sprintf(#at_stsbuf, "HANG");
		else if (res == 3) sprintf(#at_stsbuf, "LAUNCHFAIL");
		else sprintf(#at_stsbuf, "no status");
	}
	sprintf(#at_line, "%s %s\n", url, #at_stsbuf);
	statw(#at_line);
}

// Persist progress so a hard system freeze (needing a manual reboot) can be
// resumed instead of restarting all 900+ URLs. resume.txt holds three numbers:
// the next URL index to process, and the current append offsets in results.txt
// and status.txt.
void save_resume(dword next_i)
{
	char sbuf[64];
	sprintf(#sbuf, "%i %i %i\n", next_i, at_fpos, at_spos);
	CreateFile(strlen(#sbuf), #sbuf, #at_resumepath);
}

// Read resume.txt; returns the next index to process (0 if none), and sets
// at_fpos/at_spos to the saved results.txt/status.txt offsets. A resume.txt
// left by an older build holds only two numbers; at_spos then stays 0.
dword load_resume()
{
	char rbuf[64];
	dword nexti, p;
	at_fpos = 0;
	at_spos = 0;
	if (!file_exists(#at_resumepath)) return 0;
	for (p = 0; p < 64; p++) DSBYTE[#rbuf + p] = 0;
	ReadFile(0, 63, #rbuf, #at_resumepath);
	nexti = atoi(#rbuf);
	p = #rbuf;
	while (DSBYTE[p] != 0) && (DSBYTE[p] != ' ') p++;
	if (DSBYTE[p] == ' ') {
		p++;
		at_fpos = atoi(p);
		while (DSBYTE[p] != 0) && (DSBYTE[p] != ' ') p++;
		if (DSBYTE[p] == ' ') {
			p++;
			at_spos = atoi(p);
		}
	}
	return nexti;
}

void read_meminfo()
{
	EAX = 18;
	EBX = 20;
	ECX = #at_mi;
	$int 0x40
}

void main()
{
	dword i, url, n, start_i;
	int pid, slot;
	dword start, elapsed, res;
	dword k, nthr;
	dword fmb, hmb, blk;
	char pad[8];
	char slug[72];
	char base[84];

	load_dll(libConsole, #con_init, 0);
	// If /sys/lib/console.obj was not found, load_dll() already popped an
	// @notify with the library path, but con_init stays unresolved (equal to
	// its name-string) -- calling it would page-fault before the popup is
	// seen. Show a clear @notify and exit cleanly instead.
	if (con_init == #a_con_init) {
		notify("'NetSurf autotest: /sys/lib/console.obj not found' -E");
		ExitProcess();
	}
	con_init stdcall (-1, -1, -1, -1, "NetSurf web autotest");

	CreateDir(#at_outdir);

	sprintf(#at_respath, "%s/results.txt", #at_outdir);
	sprintf(#at_resumepath, "%s/resume.txt", #at_outdir);
	sprintf(#at_statpath, "%s/status.txt", #at_outdir);

	// Resume after a reboot if resume.txt exists; else start fresh.
	start_i = load_resume();
	if (start_i == 0) {
		CreateFile(0, #at_param, #at_respath);   // truncate/create empty
		at_fpos = 0;
		sprintf(#at_line, "# NetSurf autotest  idx result time url\n");
		logw(#at_line);
		read_meminfo();
		sprintf(#at_line, "# baseline F=%i H=%i B=%i\n",
			ESDWORD[#at_mi+4] / 256, ESDWORD[#at_mi+16] / 1048576,
			ESDWORD[#at_mi+24]);
		logw(#at_line);
	} else {
		sprintf(#at_line, "Resuming from URL %i\n", start_i);
		con_write_asciiz stdcall (#at_line);
	}

	// TEMP: capture the kernel debug board (K:SR reaper lines, fault dumps)
	// ourselves via sysfn 63.2 into OUTDIR/board.txt. The external BOARD app
	// is NOT launched: two readers would steal bytes from each other.
	sprintf(#at_boardpath, "%s/board.txt", #at_outdir);
	CreateFile(0, #at_bbuf, #at_boardpath);   // truncate/create empty
	at_bpos = 0;
	drain_board();                            // boot messages incl. [SOCKREAP] marker

	n = urls_count();
	sprintf(#at_line, "NetSurf autotest: %i URLs\nOutput: %s\n\n", n, #at_outdir);
	con_write_asciiz stdcall (#at_line);

	i = start_i;
	while (i < n) {
		// List entries are bare hosts; only prepend the scheme when the
		// entry did not bring one of its own.
		url = at_urls[i];
		if (strstr(url, "://")) strlcpy(#at_url, url, 299);
		else sprintf(#at_url, "http://%s", url);
		url = #at_url;

		// Checkpoint the NEXT index BEFORE launching, so if THIS URL hard-
		// freezes the whole system, a reboot resumes past it (no re-freeze
		// loop). at_fpos here is the end of results for URLs < i, which is
		// also correct if this URL froze and wrote nothing.
		save_resume(i + 1);

		// Screenshots are named "00001_bbc.com.png": the 1-based index
		// keeps them in run order, the host says what they are.
		pad5(i + 1, #pad);
		url_slug(url, #slug);
		sprintf(#base, "%s_%s", #pad, #slug);
		sprintf(#at_shot, "%s/%s.png", #at_outdir, #base);
		DeleteFile(#at_shot);
		// Stale .sts/.log from an earlier run would be read as this
		// URL's. Both are NetSurf's own output: it names its trace from
		// the screenshot path it was given (see nsk_log_open()).
		sprintf(#at_stspath, "%s/%s.sts", #at_outdir, #base);
		DeleteFile(#at_stspath);
		sprintf(#at_stspath, "%s/%s.log", #at_outdir, #base);
		DeleteFile(#at_stspath);

		sprintf(#at_param, "S %s %s", #at_shot, url);

		sprintf(#at_line, "%i. %s ... ", i, url);
		con_write_asciiz stdcall (#at_line);

		pid = RunProgram(#at_nspath, #at_param);
		start = GetStartTime();
		res = 3;                       // 3 = LAUNCHFAIL
		if (pid > 0) {
			res = 0;
			while (1) {
				pause(POLL_CS);
				drain_board();     // keep the 4K kernel ring from wrapping
				slot = GetProcessSlot(pid);
				if (slot == 0) {       // NetSurf process ended
					if (file_exists(#at_shot)) res = 0;   // OK
					else res = 1;                      // CRASH
					break;
				}
				elapsed = GetStartTime();
				elapsed -= start;
				if (elapsed > URL_TIMEOUT_CS) {
					KillProcess(pid);
					pause(150);
					res = 2;           // HANG
					break;
				}
			}
		}

		elapsed = GetStartTime();
		elapsed -= start;
		elapsed /= 100;                // seconds

		// Total threads in the system AFTER this run: a steady ramp here
		// means dead runs leave zombie slots behind (256-slot table).
		nthr = GetProcessInfo(#at_procbuf, -1);

		read_meminfo();
		fmb = ESDWORD[#at_mi+4] / 256;
		hmb = ESDWORD[#at_mi+16] / 1048576;
		blk = ESDWORD[#at_mi+24];

		sprintf(#at_line, "# launched pid %i\n", pid);
		debug(#at_line);
		for (k = 1; k <= nthr; k++) {
			GetProcessInfo(#at_procbuf, k);
			if (strstr(#at_procbuf + 10, "netsurf")) {
				sprintf(#at_line, "# slot %i pid %i mem %i kb\n",
					k, ESDWORD[#at_procbuf+30],
					ESDWORD[#at_procbuf+26] / 1024);
				debug(#at_line);
			}
		}

		drain_board();     // grab this run's kernel output (K:SR mark/reap)

		if (res == 0) con_write_asciiz stdcall ("OK\n");
		else if (res == 1) con_write_asciiz stdcall ("CRASH\n");
		else if (res == 2) con_write_asciiz stdcall ("HANG\n");
		else con_write_asciiz stdcall ("LAUNCHFAIL\n");

		if (res == 0) sprintf(#at_line, "%s OK %i s T=%i F=%i H=%i B=%i %s\n", #base, elapsed, nthr, fmb, hmb, blk, url);
		else if (res == 1) sprintf(#at_line, "%s CRASH %i s T=%i F=%i H=%i B=%i %s\n", #base, elapsed, nthr, fmb, hmb, blk, url);
		else if (res == 2) sprintf(#at_line, "%s HANG %i s T=%i F=%i H=%i B=%i %s\n", #base, elapsed, nthr, fmb, hmb, blk, url);
		else sprintf(#at_line, "%s LAUNCHFAIL %i s T=%i F=%i H=%i B=%i %s\n", #base, elapsed, nthr, fmb, hmb, blk, url);
		logw(#at_line);

		collect_status(#base, url, res);


		i++;
	}

	DeleteFile(#at_resumepath);   // finished cleanly -> next run starts fresh
	drain_board();                // final board flush
	con_write_asciiz stdcall ("\nDone. Results in results.txt\n");
	con_exit stdcall (0);
	ExitProcess();
}
