#ifndef FREN_EXTRACT_PROTO_H
#define FREN_EXTRACT_PROTO_H

#include "extract.h"

/* Messages between fren and its extraction worker. fren doesn't trust the replies: the
 * worker parses files from strangers, so everything it sends is checked here. */

#define EP_REQUEST_BYTES 32
#define EP_REPLY_BYTES   20                 /* header; then text, then the marks */
#define EP_MARK_BYTES    12
#define EP_MAX_FILE      (50u << 20)

typedef struct { uint32_t format; uint64_t size, handle; } EpRequest;
typedef struct { ExtractStatus status; uint32_t text_len, mark_count; } EpReply;

void ep_request_encode(const EpRequest *r, uint8_t out[EP_REQUEST_BYTES]);
bool ep_request_decode(const uint8_t in[EP_REQUEST_BYTES], EpRequest *r);

void ep_reply_encode(const EpReply *r, uint8_t out[EP_REPLY_BYTES]);
/* False unless the lengths are within the caps and fit the status. */
bool ep_reply_decode(const uint8_t in[EP_REPLY_BYTES], EpReply *r);
size_t ep_body_bytes(const EpReply *r);
void ep_marks_encode(const DocMark *m, int count, uint8_t *out);
/* `n` must be ep_body_bytes(r). False, with `out` empty, for invalid UTF-8, or marks that are
 * out of order, out of range or inside a character. */
bool ep_body_decode(const EpReply *r, const uint8_t *body, size_t n, DocText *out);

#endif
