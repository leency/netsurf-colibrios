/* hello.c -- a ColibriOS window, the classic way: one loop over fn10. */
#include <stdio.h>
#include <string.h>
#include <sys/ksys.h>

#define BTN_CLOSE 1

static void draw(void)
{
	_ksys_start_draw();
	_ksys_create_window(200, 150, 320, 200, "VS Code on ColibriOS",
			    0x1e1e1e, 0x34);
	_ksys_draw_text("Hello from Monaco!", 40, 60, 0, 0x90ffffff);
	_ksys_end_draw();
}

int main(void)
{
	_ksys_set_event_mask(KSYS_EVM_REDRAW | KSYS_EVM_KEY | KSYS_EVM_BUTTON);
	for (;;) {
		switch (_ksys_get_event()) {
		case KSYS_EVENT_REDRAW:
			draw();
			break;
		case KSYS_EVENT_KEY:
			_ksys_get_key();
			break;
		case KSYS_EVENT_BUTTON:
			if (_ksys_get_button() == BTN_CLOSE)
				return 0;
			break;
		}
	}
}
