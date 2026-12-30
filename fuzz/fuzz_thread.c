// A thread file (ai/thread_file) from arbitrary bytes: decoding never crashes, and a thread
// that decodes is written back as text that decodes to the same thread.
#include "ai/thread_file.h"

static bool same_notes(const Transcript *a, const Transcript *b) {
    if (a->notes.len != b->notes.len) return false;
    for (usize i = 0; i < a->notes.len; i++) {
        const Note *x = &a->notes.items[i], *y = &b->notes.items[i];
        if (x->kind != y->kind || x->status != y->status || strcmp(x->id, y->id) ||
            x->text.len != y->text.len || x->detail.len != y->detail.len)
            return false;
    }
    return true;
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *arena = arena_new(0);
    ThreadRecord r;
    Str why = S("");
    if (thread_decode((Str){(const char *)data, size}, &r, arena, &why)) {
        ASSERT(thread_id_valid(str_from_cstr(r.id)));
        ByteBuf out = {0};
        thread_encode(&r, &out);
        ThreadRecord back;
        ASSERT(thread_decode((Str){(const char *)out.items, out.len}, &back, arena, &why));
        ASSERT(!strcmp(back.id, r.id) && !strcmp(back.name, r.name));
        ASSERT(!strcmp(back.review, r.review) && !strcmp(back.proposals, r.proposals));
        ASSERT(same_notes(&back.transcript, &r.transcript));
        ASSERT(back.conversation.messages.len == r.conversation.messages.len);
        ASSERT(back.conversation.context == r.conversation.context);
        ASSERT(back.queue.items.len == r.queue.items.len);
        ASSERT(str_eq(back.draft, r.draft));
        char title[96];
        thread_title(str_from_cstr(back.name), &back.transcript, title, sizeof title);
        thread_record_free(&back);
        array_free(&out);
        thread_record_free(&r);
    } else {
        ASSERT(why.len > 0);
    }
    arena_free(arena);
    return 0;
}
