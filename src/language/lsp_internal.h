#ifndef WYE_LSP_INTERNAL_H
#define WYE_LSP_INTERNAL_H

#include "language/lsp.h"

// The server's capabilities object; NULL before it is ready.
const JsonValue *lsp_doc_capabilities(const LspDoc *doc);

#endif
