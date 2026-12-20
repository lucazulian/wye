// ai/agent_plan: the plan an agent writes in plan mode (its write_plan tool), as the person
// reviews it before anything is changed: its Markdown, the steps it is divided into, the
// person's comments on them, and its version. Headless.
//
// A step begins at a line, outside fenced code, that is a heading ("## Tests") or an item of a
// numbered list at the left margin ("3. Change the parser"), and runs to the next one. Text
// before the first step is no step; a comment can also be on the whole plan. Each comment
// keeps the first line of its step, so that it stays with that step when the agent writes the
// plan again, and is said to be on an earlier version when no step of the new one begins so.
//
// What a model writes is untrusted: the text is bounded, and so are the comments; a plan read
// back from a thread's file is checked as hostile input.
//
//   AgentPlan p = {0};
//   agent_plan_write(&p, text, call_id, &why);
//   agent_plan_comment(&p, 2, S("Keep the old name as well"), &why);
//   Str message = agent_plan_feedback(&p, arena, PLAN_VERDICT_PROCEED);
#ifndef WYE_AI_AGENT_PLAN_H
#define WYE_AI_AGENT_PLAN_H

#include "base/arena.h"
#include "base/array.h"
#include "base/json.h"
#include "base/str.h"

#define AGENT_PLAN_MAX KB(256)       // bytes of a plan
#define AGENT_PLAN_STEPS_MAX 200     // steps told apart; the rest belong to the last one
#define AGENT_PLAN_COMMENTS_MAX 100  // comments kept on one plan
#define AGENT_PLAN_COMMENT_MAX KB(8) // bytes of one comment
#define AGENT_PLAN_QUOTE_MAX 200     // bytes kept of a step's first line
#define AGENT_PLAN_WHOLE UINT32_MAX  // the step of a comment on the whole plan

typedef struct AgentPlanStep {
    u32 start, end; // bytes of the plan's text: from its first line to the next step
    u32 indent;     // the width of its list marker ("12. " is 4), 0 for a heading
} AgentPlanStep;

typedef struct AgentPlanComment {
    u32 step;    // where it was written, or AGENT_PLAN_WHOLE
    char *quote; // that step's first line, as agent_plan_step_title gives it; "" for the whole
    char *text;
} AgentPlanComment;

typedef struct AgentPlan {
    char *text;    // NULL: no plan was written
    u32 version;   // 1 for the first one written
    u32 approved;  // the version the person approved, 0 for none
    char call[80]; // the tool call that wrote this version, whose note shows it
    Array(AgentPlanComment) comments;
} AgentPlan;

void agent_plan_free(AgentPlan *p);

// The steps of a text, in order; how many were written to out (at most cap).
u32 agent_plan_steps(Str text, AgentPlanStep *out, u32 cap);
// The first line of a step without its marker, trimmed and cut at AGENT_PLAN_QUOTE_MAX bytes.
Str agent_plan_step_title(Str text, AgentPlanStep step);

// A new version of the plan, written by the call with id `call`. The comments not sent yet
// stay. False, and nothing changes, when the text is empty, too long or not UTF-8.
bool agent_plan_write(AgentPlan *p, Str text, Str call, const char **error);
// A comment of the person's on step `step` (from 0) or on AGENT_PLAN_WHOLE. False when there
// is no plan or no such step, the text is empty, too long or not UTF-8, or there are too many.
bool agent_plan_comment(AgentPlan *p, u32 step, Str text, const char **error);
bool agent_plan_uncomment(AgentPlan *p, u32 index);
// The step of the plan as it is now that comment `index` is on: its own when that step still
// begins with its quote, else the first that does. AGENT_PLAN_WHOLE for one on the whole plan,
// -1 when no step begins so any more (it was on an earlier version).
i64 agent_plan_comment_step(const AgentPlan *p, u32 index);

typedef enum AgentPlanVerdict {
    PLAN_VERDICT_PROCEED,  // carry it out
    PLAN_VERDICT_DELEGATE, // carry it out, the independent steps in delegated threads
    PLAN_VERDICT_REVISE,   // write it again with the comments
} AgentPlanVerdict;

// What the agent is sent for the person's verdict: the verdict and every comment with the
// step it is on.
Str agent_plan_feedback(const AgentPlan *p, Arena *arena, AgentPlanVerdict verdict);
// The verdict was sent: the comments are gone, and a plan carried out is approved.
void agent_plan_sent(AgentPlan *p, AgentPlanVerdict verdict);

// The plan as the agent panel shows it, in Markdown: a title, the text with the comments under
// their steps, and, while `open` (the newest version, not approved, nothing under way), links
// "wye-plan:comment:N", "wye-plan:comment:all", "wye-plan:remove:K", "wye-plan:revise",
// "wye-plan:proceed", "wye-plan:delegate" and "wye-plan:open".
Str agent_plan_card(const AgentPlan *p, Arena *arena, bool open, bool delegate);

void agent_plan_encode(const AgentPlan *p, JsonWriter *w);
// Fills *out (zeroed first) from what agent_plan_encode wrote. False, and nothing allocated,
// when it is not such a plan.
bool agent_plan_decode(const JsonValue *v, AgentPlan *out);

#endif
