// language/rpc: the message framing shared by the Language Server Protocol
// and the Debug Adapter Protocol: "Content-Length: N\r\n\r\n" and N bytes.
#ifndef WYE_RPC_H
#define WYE_RPC_H

#include "base/array.h"
#include "base/str.h"

#define RPC_MAX_MESSAGE MB(256)

// Takes the next complete message from in, starting at *pos, and moves *pos
// past it. Returns 1 for a message, 0 when more bytes are needed, -1 when
// the stream makes no sense.
int rpc_next(const ByteBuf *in, usize *pos, Str *body);
// Appends a framed message to out.
void rpc_frame(ByteBuf *out, Str body);

#endif
