// The convergence scenario shared by the fuzz target and the unit tests.
#ifndef WYE_CONVERGE_H
#define WYE_CONVERGE_H

#include "base/base.h"

// Interprets data as a script: N in-memory replicas make random edits, undos
// and selection changes, and exchange operations through per-replica inboxes
// delivered in random order, with duplicates. At the end every replica must
// hold the same text and pass buf_check. Aborts on any violation.
// replicas == 0 lets the script choose between 2 and 5.
void converge_run(const u8 *data, usize len, u32 replicas);

#endif
