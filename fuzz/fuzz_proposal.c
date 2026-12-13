// The comments an agent proposes (ai/proposal), from arbitrary text: splitting never crashes,
// the parts are the text in order, and every block written again reads as the same proposal.
#include "ai/proposal.h"

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *arena = arena_new(0);
    Str said = {(const char *)data, size};
    ProposalPart *parts;
    u32 n = proposal_split(arena, said, &parts);
    usize at = 0;
    for (u32 i = 0; i < n; i++) {
        ASSERT(parts[i].text.len && parts[i].text.ptr == said.ptr + at);
        at += parts[i].text.len;
        if (parts[i].kind != PROPOSAL_BLOCK) continue;
        const Proposal *p = &parts[i].p;
        ASSERT(p->text.len);
        ASSERT(p->summary || (p->path.len && p->first >= 1 && p->first <= p->last &&
                              p->last <= PROPOSAL_LINE_MAX));
        // Written again, a block reads back the same, when its values can be written.
        if (str_find_char(p->path, '"') == STR_NPOS && str_find(p->text, S("<wye-")) == STR_NPOS &&
            str_find(p->text, S("</wye-")) == STR_NPOS) {
            ProposalPart *again;
            ASSERT(proposal_split(arena, proposal_format(arena, p), &again) == 1);
            ASSERT(again[0].kind == PROPOSAL_BLOCK && str_eq(again[0].p.path, p->path) &&
                   again[0].p.first == p->first && again[0].p.last == p->last &&
                   again[0].p.left == p->left && again[0].p.id == p->id &&
                   str_eq(again[0].p.text, p->text));
        }
        proposal_where(arena, p);
    }
    ASSERT(at == size);
    ProposalList *list = arena_alloc_n(arena, ProposalList, 1);
    list->count = 0;
    proposal_collect(list, parts, n, 0, NULL);
    ASSERT(list->count <= PROPOSALS_MAX);
    arena_free(arena);
    return 0;
}
