#include "kolibri_http.h"

int kolibri_http_init(void)
{
  int asm_init_status = init_network_asm();

  if(asm_init_status == 0)
    return 0;
  else
    return 1;
}

/* http.obj stamps http_msg.timestamp once, when the handle is created, and
   only refreshes it when bytes actually arrive (http.asm, "Update timestamp").
   Its 5 second idle limit (TIMEOUT = 500 centiseconds) therefore starts
   ticking at http_post_asm() time -- i.e. BEFORE the request body has been
   sent. Uploading a file and waiting for the server to digest it easily
   exceeds that, and http_receive then reports FLAG_TIMEOUT_ERROR on a
   connection that is perfectly healthy (posting to phpBB with an attachment
   failed exactly this way). Restamp it as we send, so the idle timer measures
   what it is meant to measure: silence after we stopped talking. */
static unsigned int http_now_cs(void)
{
  unsigned int now;

  __asm__ __volatile__("int $0x40" : "=a"(now) : "a"(26), "b"(9));
  return now;
}

static void http_touch_timestamp(struct http_msg *handle)
{
  handle->timestamp = http_now_cs();
}

/* Sleep for one centisecond (fn 5), letting the TCP stack drain the socket's
   transmit buffer before we try again. */
static void http_send_backoff(void)
{
  __asm__ __volatile__("int $0x40" : : "a"(5), "b"(1) : "memory");
}

/* Give up only after this long with no byte accepted by the stack. Generous:
   a stalled-but-alive upload is far more common than a dead socket, and the
   fetcher's own watchdog catches the dead case anyway. */
#define HTTP_SEND_STALL_CS 3000u

/* Hand the stack at most this much per syscall, and pause between slices.

   The socket's ring buffer is 128 KB (SOCKET_BUFFER_SIZE in the kernel's
   stack.inc) and socket_send_tcp returns the number of bytes it accepted, so
   a large write succeeds outright and reports full success. The catch is what
   happens next: send calls tcp_output exactly once, which pushes only as much
   as the current window allows, and the remainder sits in the buffer waiting
   for something to flush it. A client that then merely polls recv never
   provides that something, so the transfer stops dead partway through. A
   10107 byte upload reproducibly delivered its first 8698 bytes and then
   nothing at all -- the server sat waiting for a body that was already sitting
   in our own send buffer.

   Slicing keeps the queue short and gives every slice its own tcp_output, so
   the data actually leaves the machine. 1 KB is comfortably below one window
   and costs a syscall per kilobyte, which is nothing next to the disk read
   feeding it. */
#define HTTP_SEND_SLICE 1024

/* Push a request body out in full.

   http.obj's send is a thin wrapper over the non-blocking socket syscall
   (HTTP_send in http.asm): it returns -1/EWOULDBLOCK whenever the transmit
   buffer is full, which on a ColibriOS socket happens every few kilobytes.
   The previous version retried five times with no pause and never reset the
   counter after a successful chunk, so those five strikes were spent almost
   instantly on any body larger than one buffer -- it then returned quietly,
   leaving the request truncated. The server sat waiting for the rest of the
   announced Content-Length and the fetch died on a timeout (a 92 KB image
   upload failed exactly this way). Retry with a real backoff instead, and
   bound the whole thing by time-without-progress rather than by a fixed
   strike count.

   Returns the number of bytes actually handed to the stack, so the caller can
   tell a complete body from a truncated one. */
int http_send(struct http_msg *handle, char *data, int remaining_length) {

  int total_sent = 0;
  unsigned int last_progress = http_now_cs();

  while(remaining_length > 0) {
    int want = remaining_length > HTTP_SEND_SLICE ? HTTP_SEND_SLICE
                                                  : remaining_length;
    int sent = http_send_asm(handle, data + total_sent, want);

    if(sent <= 0) {
      /* -1 is EWOULDBLOCK in practice (the only other failure, a closed
         connection, is reported by the receive path as a socket error). */
      if ((http_now_cs() - last_progress) > HTTP_SEND_STALL_CS) {
        debug_board_write_str("ERROR: HTTP LIBRARY : Could not send data.\n");
        break;
      }
      http_send_backoff();
      continue;
    }

    remaining_length -= sent;
    total_sent += sent;
    last_progress = http_now_cs();
    http_touch_timestamp(handle);

    /* Let the stack drain the slice we just queued before adding the next
       one -- see the note on HTTP_SEND_SLICE above. */
    if (remaining_length > 0)
      http_send_backoff();
  }

  http_touch_timestamp(handle);
  return total_sent;
}
