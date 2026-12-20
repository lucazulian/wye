// The plan an agent writes for review (ai/agent_plan), from arbitrary text: the steps are in
// order inside the text, a plan written, commented and shown never crashes, and what is kept in
// a thread's file reads back the same. The same bytes are also read as a plan from a file.
#include "ai/agent_plan.h"

#include "base/utf8.h"

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *arena = arena_new(0);
    Str text = {(const char *)data, size};
    AgentPlanStep steps[AGENT_PLAN_STEPS_MAX];
    u32 n = agent_plan_steps(text, steps, AGENT_PLAN_STEPS_MAX);
    for (u32 i = 0; i < n; i++) {
        ASSERT(steps[i].start < steps[i].end && steps[i].end <= size);
        ASSERT(i == 0 || steps[i].start == steps[i - 1].end);
        Str title = agent_plan_step_title(text, steps[i]);
        ASSERT(title.len <= AGENT_PLAN_QUOTE_MAX);
    }
    AgentPlan p = {0};
    const char *why;
    if (agent_plan_write(&p, text, S("call"), &why)) {
        ASSERT(p.version == 1);
        for (u32 i = 0; i <= n; i++)
            agent_plan_comment(&p, i < n ? i : AGENT_PLAN_WHOLE, S("a comment\non two lines"),
                               &why);
        agent_plan_write(&p, str_sub(text, size / 2, size), S("again"), &why);
        for (u32 i = 0; i < p.comments.len; i++) {
            i64 step = agent_plan_comment_step(&p, i);
            ASSERT(step == -1 || step == AGENT_PLAN_WHOLE || step < AGENT_PLAN_STEPS_MAX);
        }
        Str card = agent_plan_card(&p, arena, true, true);
        ASSERT(utf8_valid(card));
        agent_plan_feedback(&p, arena, PLAN_VERDICT_REVISE);
        ByteBuf out = {0};
        JsonWriter w = json_writer(&out);
        agent_plan_encode(&p, &w);
        AgentPlan back;
        JsonValue *v = json_parse(arena, (Str){(const char *)out.items, out.len}, NULL);
        ASSERT(v && agent_plan_decode(v, &back));
        ASSERT(back.version == p.version && back.comments.len == p.comments.len);
        ASSERT(str_eq(str_from_cstr(back.text), str_from_cstr(p.text)));
        agent_plan_free(&back);
        array_free(&out);
    }
    agent_plan_free(&p);
    JsonValue *v = json_parse(arena, text, NULL);
    if (v && agent_plan_decode(v, &p)) {
        agent_plan_card(&p, arena, true, false);
        agent_plan_free(&p);
    }
    arena_free(arena);
    return 0;
}
