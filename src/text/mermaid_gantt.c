// Gantt charts ("gantt"), as Mermaid 11 schedules and draws them.
//
// Understood, keywords in any case as Mermaid's lexer takes them: title, accTitle, accDescr,
// accDescription; dateFormat with the tokens of dayjs that Mermaid's dates use (YYYY YY MMMM
// MMM MM M DD D dddd ddd dd d HH H hh h mm m ss s SSS SS S A a X x, text in [brackets], and any
// other character as itself), read strictly as dayjs reads them (the date written back must be
// the text given), and when that fails an ISO date (2024-01-15, maybe with a time) as
// JavaScript's Date reads it; axisFormat with d3's directives (%a %A %b %B %c %d %e %f %H %I %j
// %L %m %M %p %q %Q %s %S %u %U %V %w %W %x %X %y %Y %Z %%, with the padding flags - _ 0);
// tickInterval (1day, 2week, 15minute... from millisecond to month, ignored when malformed or
// when it would make more than 10000 ticks, as in Mermaid); excludes and includes (weekends,
// weekday names, dates written in the date format or as YYYY-MM-DD); weekday (the day weekly
// ticks fall on); weekend friday|saturday; inclusiveEndDates; topAxis; todayMarker (read and
// never drawn: a picture must not depend on the day it is drawn); click lines (read, nothing
// to click); sections; and tasks `Name : tags, id, start, end` where the tags active, done,
// crit, milestone and vert come first, the id is given only with three fields, the start is a
// date or `after id1 id2` (the latest end among them) and the end is a date, `until id1 id2`
// (the earliest start among them) or a duration (a number and ms, s, m, h, d, w, M or y, days
// and weeks rounded to whole days, months and years to whole ones, as dayjs adds them). One
// field is an end after the previous task; two, a start and an end. Tasks may refer to tasks
// further down. Excluded days push a task's end out and are drawn shaded, as in Mermaid.
//
// Not understood, and so refused: a start or end that names no task (Mermaid then takes
// today), a first task with no start, an end that is neither a date nor a duration (Mermaid
// then makes the task last nothing), more than three fields, ';' or '#' in a task, dates before
// year 0 or after 9999. Fields a date format leaves out are taken from 1970-01-01 at midnight
// rather than from today. Everything is in UTC: there are no time zones and days have 24 hours.
// A start written as a number with dateFormat X is read as seconds, as dayjs reads an end
// (Mermaid reads such a start as milliseconds). The compact display mode is set only by
// configuration, which the preview does not read.
//
// Laid out as Mermaid lays it out: one row per task in the order written (vert markers take no
// row), each row a band in the shade of its section (alternating); section names at the left,
// centred on their rows; tasks as bars from start to end (milestones as diamonds in the middle
// of their span), colored by state (done, active, crit and their pairs); a task's name inside
// its bar when it fits, else to the right of it, or to the left when it would run off the
// chart; vert markers as lines across the rows with their name under the axis; the time axis
// under the rows (and over them with topAxis), with a grid line at each tick, ticks chosen as
// d3 chooses them (here fewer when their labels would not fit side by side, d3 asks for ten).
// With milestones, the times start and end half a diamond in from the ends of the axis, so that
// one on the first or last day does not reach past it (Mermaid lets it).
#include "text/mermaid_draw.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define MAX_TASKS 300
#define MAX_TOKENS 128
#define MAX_TICKS 10000
#define DAY_CHECKS 400000 // days the excludes may look at, over all tasks and passes
#define TEXT_CAP 256

typedef i64 Ms; // milliseconds since 1970-01-01 00:00 UTC

#define MS_SECOND 1000LL
#define MS_MINUTE (60 * MS_SECOND)
#define MS_HOUR (60 * MS_MINUTE)
#define MS_DAY (24 * MS_HOUR)

// --- calendar -------------------------------------------------------------------------------

typedef struct Civil {
    i64 year;
    i32 month, day, hour, minute, second, ms; // month and day from 1
} Civil;

// a / b rounded down, for b > 0.
static i64 floor_div(i64 a, i64 b) {
    return a / b - (a % b < 0);
}

// Days from 1970-01-01 to a date of the proleptic Gregorian calendar (Howard Hinnant's).
static i64 days_from_civil(i64 y, i32 m, i32 d) {
    y -= m <= 2;
    i64 era = floor_div(y, 400);
    i64 yoe = y - era * 400;
    i64 doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    i64 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static Civil civil_of(Ms t) {
    i64 days = floor_div(t, MS_DAY), rest = t - days * MS_DAY;
    i64 z = days + 719468, era = floor_div(z, 146097);
    i64 doe = z - era * 146097;
    i64 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    i64 doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    i64 mp = (5 * doy + 2) / 153;
    Civil c;
    c.day = (i32)(doy - (153 * mp + 2) / 5 + 1);
    c.month = (i32)(mp < 10 ? mp + 3 : mp - 9);
    c.year = yoe + era * 400 + (c.month <= 2);
    c.hour = (i32)(rest / MS_HOUR);
    c.minute = (i32)(rest / MS_MINUTE % 60);
    c.second = (i32)(rest / MS_SECOND % 60);
    c.ms = (i32)(rest % MS_SECOND);
    return c;
}

static Ms ms_of(Civil c) {
    return days_from_civil(c.year, c.month, c.day) * MS_DAY + c.hour * MS_HOUR +
           c.minute * MS_MINUTE + c.second * MS_SECOND + c.ms;
}

static bool leap(i64 y) {
    return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

static i32 days_in_month(i64 y, i32 m) {
    static const i32 k_days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return m == 2 && leap(y) ? 29 : k_days[m - 1];
}

// 0 is Sunday.
static i32 weekday_of(Ms t) {
    return (i32)((floor_div(t, MS_DAY) % 7 + 11) % 7);
}

static i32 day_of_year(Civil c) { // from 0
    return (i32)(days_from_civil(c.year, c.month, c.day) - days_from_civil(c.year, 1, 1));
}

// Dates Mermaid can draw: years 0 to 9999.
static const Ms k_min_ms = -62167219200000LL, k_max_ms = 253402300799999LL;

static bool in_range(f64 t) {
    return t >= (f64)k_min_ms && t <= (f64)k_max_ms;
}

static const char *const k_months[12] = {"January",   "February", "March",    "April",
                                         "May",       "June",     "July",     "August",
                                         "September", "October",  "November", "December"};
static const char *const k_days[7] = {"Sunday",   "Monday", "Tuesday", "Wednesday",
                                      "Thursday", "Friday", "Saturday"};

// --- dates as dayjs writes and reads them ---------------------------------------------------

typedef enum Tok {
    T_TEXT,
    T_YYYY,
    T_YY,
    T_MMMM,
    T_MMM,
    T_MM,
    T_M,
    T_DD,
    T_D,
    T_DDDD,
    T_DDD,
    T_DD2,
    T_D1,
    T_HH,
    T_H,
    T_hh,
    T_h,
    T_mm,
    T_m,
    T_ss,
    T_s,
    T_SSS,
    T_SS,
    T_S,
    T_A,
    T_a,
    T_X,
    T_x,
} Tok;

static const struct {
    const char *text;
    Tok tok;
} k_tokens[] = {
    {"YYYY", T_YYYY}, {"YY", T_YY}, {"MMMM", T_MMMM}, {"MMM", T_MMM}, {"MM", T_MM},  {"M", T_M},
    {"DD", T_DD},     {"D", T_D},   {"dddd", T_DDDD}, {"ddd", T_DDD}, {"dd", T_DD2}, {"d", T_D1},
    {"HH", T_HH},     {"H", T_H},   {"hh", T_hh},     {"h", T_h},     {"mm", T_mm},  {"m", T_m},
    {"ss", T_ss},     {"s", T_s},   {"SSS", T_SSS},   {"SS", T_SS},   {"S", T_S},    {"A", T_A},
    {"a", T_a},       {"X", T_X},   {"x", T_x},
};

// The token at the start of a format, and its length; T_TEXT for one character as itself or
// text in brackets (*text says which).
static Tok next_token(Str f, usize *len, Str *text) {
    if (f.ptr[0] == '[') {
        usize close = str_find_char(f, ']');
        if (close != STR_NPOS) {
            *len = close + 1;
            *text = str_sub(f, 1, close);
            return T_TEXT;
        }
    }
    for (usize i = 0; i < ARRAY_LEN(k_tokens); i++) {
        Str t = str_from_cstr(k_tokens[i].text);
        if (str_starts_with(f, t)) {
            *len = t.len;
            return k_tokens[i].tok;
        }
    }
    *len = 1;
    *text = str_sub(f, 0, 1);
    return T_TEXT;
}

typedef struct Buf {
    char data[TEXT_CAP];
    usize len;
    bool over;
} Buf;

static void put(Buf *b, const char *s, usize n) {
    if (b->len + n > TEXT_CAP) {
        b->over = true;
        return;
    }
    memcpy(b->data + b->len, s, n);
    b->len += n;
}

static void putf(Buf *b, const char *fmt, i64 v) {
    char tmp[32];
    int n = snprintf(tmp, sizeof tmp, fmt, (long long)v);
    put(b, tmp, (usize)MAX(n, 0));
}

static void put_str(Buf *b, const char *s) {
    put(b, s, strlen(s));
}

// A time written in a dayjs format.
static void format_dayjs(Buf *b, Str f, Ms t) {
    Civil c = civil_of(t);
    i32 h12 = c.hour % 12 ? c.hour % 12 : 12;
    while (f.len) {
        usize len;
        Str text = {0};
        Tok tok = next_token(f, &len, &text);
        f = str_sub(f, len, f.len);
        switch (tok) {
        case T_TEXT:
            put(b, text.ptr, text.len);
            break;
        case T_YYYY:
            putf(b, "%04lld", c.year);
            break;
        case T_YY:
            putf(b, "%02lld", c.year % 100);
            break;
        case T_MMMM:
            put_str(b, k_months[c.month - 1]);
            break;
        case T_MMM:
            put(b, k_months[c.month - 1], 3);
            break;
        case T_MM:
            putf(b, "%02lld", c.month);
            break;
        case T_M:
            putf(b, "%lld", c.month);
            break;
        case T_DD:
            putf(b, "%02lld", c.day);
            break;
        case T_D:
            putf(b, "%lld", c.day);
            break;
        case T_DDDD:
            put_str(b, k_days[weekday_of(t)]);
            break;
        case T_DDD:
            put(b, k_days[weekday_of(t)], 3);
            break;
        case T_DD2:
            put(b, k_days[weekday_of(t)], 2);
            break;
        case T_D1:
            putf(b, "%lld", weekday_of(t));
            break;
        case T_HH:
            putf(b, "%02lld", c.hour);
            break;
        case T_H:
            putf(b, "%lld", c.hour);
            break;
        case T_hh:
            putf(b, "%02lld", h12);
            break;
        case T_h:
            putf(b, "%lld", h12);
            break;
        case T_mm:
            putf(b, "%02lld", c.minute);
            break;
        case T_m:
            putf(b, "%lld", c.minute);
            break;
        case T_ss:
            putf(b, "%02lld", c.second);
            break;
        case T_s:
            putf(b, "%lld", c.second);
            break;
        case T_SSS:
            putf(b, "%03lld", c.ms);
            break;
        case T_SS:
            putf(b, "%02lld", c.ms / 10);
            break;
        case T_S:
            putf(b, "%lld", c.ms / 100);
            break;
        case T_A:
            put_str(b, c.hour < 12 ? "AM" : "PM");
            break;
        case T_a:
            put_str(b, c.hour < 12 ? "am" : "pm");
            break;
        case T_X:
            putf(b, "%lld", floor_div(t, MS_SECOND));
            break;
        case T_x:
            putf(b, "%lld", t);
            break;
        }
    }
}

// Digits at the start of *in: at least `lo`, at most `hi`; their value.
static bool take_digits(Str *in, u32 lo, u32 hi, i64 *out) {
    u32 n = 0;
    i64 v = 0;
    while (n < hi && n < in->len && in->ptr[n] >= '0' && in->ptr[n] <= '9')
        v = v * 10 + (in->ptr[n++] - '0');
    if (n < lo) return false;
    *out = v;
    *in = str_sub(*in, n, in->len);
    return true;
}

static usize letters(Str in) {
    usize n = 0;
    while (n < in.len && // mutate: ignore: a line ends in a newline, never a letter
           ((in.ptr[n] >= 'a' && in.ptr[n] <= 'z') || (in.ptr[n] >= 'A' && in.ptr[n] <= 'Z')))
        n++;
    return n;
}

// A signed whole number at the start of *in. dayjs reads decimals for X too, but such a date
// is never written back as it was given, so the strict reading refuses it anyway.
static bool take_stamp(Str *in, f64 *out) {
    usize n = 0;
    if (n < in->len && (in->ptr[n] == '+' || in->ptr[n] == '-')) n++;
    usize digits = n;
    while (n < in->len && in->ptr[n] >= '0' && in->ptr[n] <= '9') n++;
    if (n == digits || n - digits > 16) return false;
    if (!mermaid_number(str_sub(*in, 0, n), out)) return false; // mutate: ignore: 16 digits
    *in = str_sub(*in, n, in->len);
    return true;
}

// A date read with a dayjs format, strictly: the date written back must be the text.
static bool parse_dayjs(Str f, Str input, Ms *out) {
    if (!f.len || input.len > TEXT_CAP) return false;
    Civil c = {1970, 1, 1, 0, 0, 0, 0};
    i32 afternoon = -1;
    bool stamp = false;
    f64 stamp_ms = 0;
    Str in = input, fmt = f;
    while (fmt.len) {
        usize len;
        Str text = {0};
        Tok tok = next_token(fmt, &len, &text);
        fmt = str_sub(fmt, len, fmt.len);
        i64 v = 0;
        bool ok = true;
        switch (tok) {
        case T_TEXT:
            ok = str_starts_with(in, text);
            if (ok) in = str_sub(in, text.len, in.len);
            break;
        case T_YYYY:
            ok = take_digits(&in, 4, 4, &v), c.year = v;
            break;
        case T_YY:
            ok = take_digits(&in, 2, 2, &v);
            c.year = v + (v > 68 ? 1900 : 2000);
            break;
        case T_MMMM:
        case T_MMM: {
            usize n = letters(in);
            ok = false;
            for (i32 k = 0; k < 12 && !ok; k++) {
                Str name = str_from_cstr(k_months[k]);
                if (tok == T_MMM) name.len = 3;
                if (str_eq(str_sub(in, 0, n), name)) ok = true, c.month = k + 1;
            }
            in = str_sub(in, n, in.len);
            break;
        }
        case T_MM:
            ok = take_digits(&in, 2, 2, &v), c.month = (i32)v; // mutate: ignore: written back
            break;
        case T_M:
            ok = take_digits(&in, 1, 2, &v), c.month = (i32)v;
            break;
        case T_DD:
            ok = take_digits(&in, 2, 2, &v), c.day = (i32)v;
            break;
        case T_D:
            ok = take_digits(&in, 1, 2, &v), c.day = (i32)v;
            break;
        case T_DDDD:
        case T_DDD:
        case T_DD2:
            in = str_sub(in, letters(in), in.len);
            break; // checked when written back
        case T_D1:
            ok = take_digits(&in, 1, 1, &v);
            break;
        case T_HH:
        case T_hh:
            ok = take_digits(&in, 2, 2, &v), c.hour = (i32)v; // mutate: ignore: written back
            break;
        case T_H:
        case T_h:
            ok = take_digits(&in, 1, 2, &v), c.hour = (i32)v;
            break;
        case T_mm:
            ok = take_digits(&in, 2, 2, &v), c.minute = (i32)v;
            break;
        case T_m:
            ok = take_digits(&in, 1, 2, &v), c.minute = (i32)v;
            break;
        case T_ss:
            ok = take_digits(&in, 2, 2, &v), c.second = (i32)v;
            break;
        case T_s:
            ok = take_digits(&in, 1, 2, &v), c.second = (i32)v;
            break;
        case T_SSS:
            ok = take_digits(&in, 3, 3, &v), c.ms = (i32)v; // mutate: ignore: written back
            break;
        case T_SS:
            ok = take_digits(&in, 2, 2, &v), c.ms = (i32)v * 10;
            break;
        case T_S:
            ok = take_digits(&in, 1, 1, &v), c.ms = (i32)v * 100;
            break;
        case T_A:
        case T_a: {
            usize n = letters(in);
            Str word = str_sub(in, 0, n);
            // Other words are refused when the date is written back.
            ok = n == 2 && (word.ptr[1] == 'm' || word.ptr[1] == 'M'); // mutate: ignore
            if (ok) afternoon = word.ptr[0] == 'p' || word.ptr[0] == 'P';
            ok = ok && (afternoon || word.ptr[0] == 'a' || word.ptr[0] == 'A');
            in = str_sub(in, n, in.len);
            break;
        }
        case T_X:
            ok = take_stamp(&in, &stamp_ms);
            stamp_ms *= 1000;
            stamp = true;
            break;
        case T_x:
            ok = take_stamp(&in, &stamp_ms);
            stamp = true;
            break;
        }
        if (!ok) return false;
    }
    if (in.len) return false;
    Ms t;
    if (stamp) {
        if (!in_range(stamp_ms)) return false;
        t = (Ms)stamp_ms;
    } else {
        if (afternoon == 1 && c.hour < 12) c.hour += 12;
        if (afternoon == 0 && c.hour == 12) c.hour = 0;
        // A day or an hour out of range is not checked here: the date it makes is not written
        // back as the text given.
        t = ms_of(c);
    }
    Buf back = {0};
    format_dayjs(&back, f, t);
    if (back.over || !str_eq((Str){back.data, back.len}, input)) return false;
    *out = t;
    return true;
}

// What JavaScript's Date makes of an ISO date: YYYY, YYYY-MM, YYYY-MM-DD, maybe with
// THH:mm, :ss, .sss and Z (or a blank for the T).
static bool parse_iso(Str in, Ms *out) {
    Civil c = {1970, 1, 1, 0, 0, 0, 0};
    i64 v;
    if (!take_digits(&in, 4, 4, &v)) return false;
    c.year = v;
    if (in.len && in.ptr[0] == '-') {
        in = str_sub(in, 1, in.len);
        if (!take_digits(&in, 2, 2, &v)) return false;
        c.month = (i32)v;
        if (in.len && in.ptr[0] == '-') {
            in = str_sub(in, 1, in.len);
            if (!take_digits(&in, 2, 2, &v)) return false;
            c.day = (i32)v;
            if (in.len && (in.ptr[0] == 'T' || in.ptr[0] == ' ')) {
                in = str_sub(in, 1, in.len);
                i64 h, mi;
                if (!take_digits(&in, 2, 2, &h) || !in.len || in.ptr[0] != ':') return false;
                in = str_sub(in, 1, in.len);
                if (!take_digits(&in, 2, 2, &mi)) return false;
                c.hour = (i32)h, c.minute = (i32)mi;
                if (in.len && in.ptr[0] == ':') {
                    in = str_sub(in, 1, in.len);
                    if (!take_digits(&in, 2, 2, &v)) return false;
                    c.second = (i32)v;
                    if (in.len && in.ptr[0] == '.') {
                        in = str_sub(in, 1, in.len);
                        if (!take_digits(&in, 3, 3, &v)) return false;
                        c.ms = (i32)v;
                    }
                }
                if (in.len == 1 && in.ptr[0] == 'Z') in = (Str){0};
            }
        }
    }
    if (in.len || c.month < 1 || c.month > 12 || c.day < 1 ||
        c.day > days_in_month(c.year, c.month) || c.hour > 23 || c.minute > 59 || c.second > 59)
        return false;
    *out = ms_of(c);
    return true;
}

// --- the chart ------------------------------------------------------------------------------

typedef enum { START_PREVIOUS, START_GIVEN } StartKind;

typedef struct Task {
    Str name, id, section, start_data, end_data;
    u8 start_kind;
    bool active, done, crit, milestone, vert;
    Str prev_id; // the id of the task written before it
    bool has_start, has_end, processed, has_render_end;
    Ms start, end, render_end;
    i32 row; // -1 for a vert marker
} Task;

typedef struct Gantt {
    Str title, date_format, axis_format, tick_interval;
    bool inclusive, top_axis;
    i32 weekday, weekend; // weekly ticks' day (0 Sunday); the weekend's first day (5 or 6)
    Str excludes[MAX_TOKENS], includes[MAX_TOKENS];
    u32 exclude_count, include_count;
    Task tasks[MAX_TASKS];
    u32 task_count, auto_ids;
    Str section;
    u64 checks; // day checks left
    bool failed;
} Gantt;

static char lower(char c) {
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

// `word` at the start of a line in any case, followed by a blank, or by the end when `alone`.
static bool keyword(Str line, const char *word, bool alone) {
    usize n = 0;
    for (; word[n]; n++)
        if (n >= line.len || lower(line.ptr[n]) != lower(word[n])) return false;
    if (n == line.len) return alone;
    return line.ptr[n] == ' ' || line.ptr[n] == '\t';
}

static bool str_eq_ci(Str a, const char *b) {
    usize n = strlen(b);
    if (a.len != n) return false;
    for (usize i = 0; i < n; i++)
        if (lower(a.ptr[i]) != lower(b[i])) return false;
    return true;
}

// A weekday's name in any case: 0 for Sunday, or -1.
static i32 day_index(Str word) {
    for (i32 d = 0; d < 7; d++)
        if (str_eq_ci(word, k_days[d])) return d;
    return -1;
}

// Mermaid's excludes and includes: lower case, split at blanks and commas, kept once each.
static bool add_tokens(Arena *arena, Str text, Str *list, u32 *count) {
    usize at = 0;
    while (at < text.len) {
        while (at < text.len && // mutate: ignore: a line is followed by a newline
               (text.ptr[at] == ' ' || text.ptr[at] == '\t' || text.ptr[at] == ','))
            at++;
        usize end = at;
        while (end < text.len && text.ptr[end] != ' ' && text.ptr[end] != '\t' &&
               text.ptr[end] != ',')
            end++;
        if (end == at) break;
        char *low = arena_push(arena, end - at, 1);
        for (usize i = at; i < end; i++) low[i - at] = lower(text.ptr[i]);
        Str token = {low, end - at};
        at = end;
        bool known = false;
        for (u32 i = 0; i < *count && !known; i++) known = str_eq(list[i], token);
        if (known) continue;
        if (*count == MAX_TOKENS) return false;
        list[(*count)++] = token;
    }
    return true;
}

static bool has_token(const Str *list, u32 count, Str token) {
    for (u32 i = 0; i < count; i++)
        if (str_eq(list[i], token)) return true;
    return false;
}

// Whether a day is excluded: Mermaid's isInvalidDate.
static bool excluded(const Gantt *g, Ms t) {
    Buf formatted = {0}, day = {0};
    format_dayjs(&formatted, str_trim(g->date_format), t);
    format_dayjs(&day, S("YYYY-MM-DD"), t);
    Str f = {formatted.data, formatted.len}, d = {day.data, day.len};
    if (has_token(g->includes, g->include_count, f) || has_token(g->includes, g->include_count, d))
        return false;
    i32 iso = weekday_of(t) ? weekday_of(t) : 7;
    if (has_token(g->excludes, g->exclude_count, S("weekends")) &&
        (iso == g->weekend || iso == g->weekend + 1))
        return true;
    char name[16];
    const char *full = k_days[weekday_of(t)];
    usize n = strlen(full);
    for (usize i = 0; i < n; i++) name[i] = lower(full[i]);
    if (has_token(g->excludes, g->exclude_count, (Str){name, n})) return true;
    return has_token(g->excludes, g->exclude_count, f) ||
           has_token(g->excludes, g->exclude_count, d);
}

static i32 find_task(const Gantt *g, Str id) {
    // Mermaid keeps the last task of an id.
    for (u32 i = g->task_count; i-- > 0;)
        if (str_eq(g->tasks[i].id, id)) return (i32)i;
    return -1;
}

// The task among `ids` (separated by single blanks, as Mermaid splits them) that `after`
// (latest end) or `until` (earliest start) picks, as Mermaid compares them: false when none of
// them is a task; *ready false while the one picked is not scheduled yet.
static bool pick_task(const Gantt *g, Str ids, bool by_end, Ms *out, bool *ready) {
    i32 best = -1;
    usize at = 0;
    while (at <= ids.len) {
        usize end = at;
        while (end < ids.len && ids.ptr[end] != ' ') end++;
        i32 t = find_task(g, str_sub(ids, at, end));
        at = end + 1;
        if (t < 0) continue;
        const Task *a = &g->tasks[t];
        if (best < 0) {
            best = t;
            continue;
        }
        const Task *b = &g->tasks[best];
        // JavaScript's comparisons with an undefined time are false.
        if (by_end ? (a->has_end && b->has_end && a->end > b->end)
                   : (a->has_start && b->has_start && a->start < b->start))
            best = t;
    }
    if (best < 0) return false;
    const Task *b = &g->tasks[best];
    *ready = by_end ? b->has_end : b->has_start;
    if (*ready) *out = by_end ? b->end : b->start;
    return true;
}

// `after` or `until` followed by ids of [0-9A-Za-z_- ]: the ids.
static bool reference(Str text, const char *word, Str *ids) {
    if (!mermaid_word(text, word, NULL) || text.len == strlen(word)) return false;
    Str rest = mermaid_rest(text, strlen(word));
    usize n = 0;
    while (n < rest.len) {
        char c = rest.ptr[n];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '_' || c == '-' || c == ' '))
            break;
        n++;
    }
    *ids = str_sub(rest, 0, n);
    return n > 0;
}

static bool parse_date(const Gantt *g, Str text, Ms *out) {
    return parse_dayjs(str_trim(g->date_format), text, out) || parse_iso(text, out);
}

// dayjs's add: whole days and months as the calendar counts them, the rest in milliseconds.
static bool add_duration(Ms from, Str text, Ms *out) {
    // ^(\d+(?:\.\d+)?)(ms|[Mdhmswy])$
    usize n = 0;
    while (n < text.len && text.ptr[n] >= '0' && text.ptr[n] <= '9') n++;
    if (!n) return false;
    if (n + 1 < text.len && text.ptr[n] == '.' && text.ptr[n + 1] >= '0' &&
        text.ptr[n + 1] <= '9') {
        n++;
        while (n < text.len && text.ptr[n] >= '0' && text.ptr[n] <= '9') n++;
    }
    Str unit = str_sub(text, n, text.len);
    f64 v;
    // A number of 20 digits or more is out of range anyway, so `>=` there changes nothing.
    if (n > 20 || !mermaid_number(str_sub(text, 0, n), &v)) return false; // mutate: ignore
    f64 step = str_eq(unit, S("ms"))  ? 1
               : str_eq(unit, S("s")) ? MS_SECOND
               : str_eq(unit, S("m")) ? MS_MINUTE
               : str_eq(unit, S("h")) ? MS_HOUR
                                      : 0;
    if (step) {
        f64 t = (f64)from + trunc(v * step);
        if (!in_range(t)) return false;
        *out = (Ms)t;
        return true;
    }
    if (str_eq(unit, S("d")) || str_eq(unit, S("w"))) {
        f64 days = floor(v * (str_eq(unit, S("w")) ? 7 : 1) + 0.5); // Math.round
        f64 t = (f64)from + days * MS_DAY;
        if (!in_range(t)) return false;
        *out = (Ms)t;
        return true;
    }
    if (!str_eq(unit, S("M")) && !str_eq(unit, S("y"))) return false;
    f64 months = trunc(v) * (str_eq(unit, S("y")) ? 12 : 1);
    if (months > 12 * 10000) return false; // mutate: ignore: the year is checked below
    Civil c = civil_of(from);
    i64 total = c.year * 12 + (c.month - 1) + (i64)months;
    c.year = floor_div(total, 12);
    c.month = (i32)(total - c.year * 12) + 1;
    if (c.year > 9999) return false;
    c.day = MIN(c.day, days_in_month(c.year, c.month));
    *out = ms_of(c);
    return true;
}

// Mermaid's checkTaskDates and fixTaskDates: each excluded day from the day after the start
// pushes the end a day further; the bar is drawn to the end before the last excluded days.
static void exclude_days(Gantt *g, Task *t) {
    Ms day = t->start + MS_DAY, end = t->end, limit = t->end + 10000 * MS_DAY;
    bool invalid = false;
    t->has_render_end = false;
    while (day <= end) {
        if (!g->checks--) {
            g->failed = true;
            return;
        }
        if (!invalid) t->render_end = end, t->has_render_end = true;
        invalid = excluded(g, day);
        if (invalid) {
            end += MS_DAY;
            if (end > limit || end > k_max_ms) {
                g->failed = true;
                return;
            }
        }
        day += MS_DAY;
    }
    t->end = end;
}

// One pass of Mermaid's compileTask over a task.
static void compile_task(Gantt *g, Task *t) {
    if (t->start_kind == START_PREVIOUS) {
        i32 prev = find_task(g, t->prev_id);
        if (prev < 0) return;
        t->has_start = g->tasks[prev].has_end;
        t->start = g->tasks[prev].end;
    } else {
        Str ids;
        Ms start;
        bool ready = true;
        if (reference(t->start_data, "after", &ids)) {
            if (!pick_task(g, ids, true, &start, &ready)) return;
        } else if (!parse_date(g, t->start_data, &start)) {
            return;
        }
        if (ready) t->start = start, t->has_start = true;
    }
    if (!t->has_start) return;
    Str ids;
    Ms end;
    bool ready = true;
    if (reference(t->end_data, "until", &ids)) {
        if (!pick_task(g, ids, false, &end, &ready)) return;
    } else if (parse_dayjs(str_trim(g->date_format), t->end_data, &end) ||
               parse_iso(t->end_data, &end)) {
        if (g->inclusive) end += MS_DAY;
    } else if (!add_duration(t->start, t->end_data, &end)) {
        return;
    }
    if (!ready) return;
    t->end = end;
    t->has_end = true;
    t->processed = true;
    Ms manual;
    bool manual_end = parse_dayjs(S("YYYY-MM-DD"), t->end_data, &manual);
    if (g->exclude_count && !manual_end) exclude_days(g, t);
}

static bool all_processed(const Gantt *g) {
    for (u32 i = 0; i < g->task_count; i++)
        if (!g->tasks[i].processed) return false;
    return true;
}

// `Name : data`.
static bool read_task(Arena *arena, Gantt *g, Str line) {
    usize colon = str_find_char(line, ':');
    if (colon == STR_NPOS || g->task_count == MAX_TASKS) return false;
    Str name = str_trim(str_sub(line, 0, colon)),
        data = str_trim(str_sub(line, colon + 1, line.len));
    if (!name.len || !data.len) return false;
    if (str_find_char(data, ';') != STR_NPOS || str_find_char(data, '#') != STR_NPOS) return false;
    Task *t = &g->tasks[g->task_count];
    *t = (Task){.name = mermaid_label(arena, name), .section = g->section};
    Str fields[3];
    u32 count = 0;
    bool tags = true;
    for (usize at = 0; at <= data.len;) {
        usize comma = str_find_char(str_sub(data, at, data.len), ',');
        usize end = comma == STR_NPOS ? data.len : at + comma;
        Str field = str_trim(str_sub(data, at, end));
        at = end + 1;
        // The tags come first, as Mermaid reads them.
        if (tags) {
            if (str_eq(field, S("active")))
                t->active = true;
            else if (str_eq(field, S("done")))
                t->done = true;
            else if (str_eq(field, S("crit")))
                t->crit = true;
            else if (str_eq(field, S("milestone")))
                t->milestone = true;
            else if (str_eq(field, S("vert")))
                t->vert = true;
            else
                tags = false;
            if (tags) continue;
        }
        if (count == 3) return false;
        fields[count++] = field;
    }
    if (!count) return false;
    if (count == 3) {
        if (!fields[0].len) return false;
        t->id = fields[0];
    } else {
        t->id = str_fmt(arena, "task%u", ++g->auto_ids);
    }
    t->start_kind = count == 1 ? START_PREVIOUS : START_GIVEN;
    t->start_data = count == 1 ? (Str){0} : fields[count - 2];
    t->end_data = fields[count - 1];
    if (!t->end_data.len) return false;
    t->prev_id = g->task_count ? g->tasks[g->task_count - 1].id : (Str){0};
    if (t->start_kind == START_PREVIOUS && !g->task_count) return false;
    g->task_count++;
    return true;
}

static bool read_line(Arena *arena, Gantt *g, Str line) {
    if (mermaid_word(line, "accTitle", ":") || mermaid_word(line, "accDescr", ":{")) return true;
    if (keyword(line, "accDescription", false)) return true;
    if (keyword(line, "title", false)) {
        g->title = mermaid_rest(line, 5);
        return true;
    }
    if (keyword(line, "dateFormat", false)) {
        g->date_format = mermaid_rest(line, 10);
        return true;
    }
    if (keyword(line, "axisFormat", false)) {
        g->axis_format = mermaid_rest(line, 10);
        return true;
    }
    if (keyword(line, "tickInterval", false)) {
        g->tick_interval = mermaid_rest(line, 12);
        return true;
    }
    if (keyword(line, "inclusiveEndDates", true)) return g->inclusive = true;
    if (keyword(line, "topAxis", true)) return g->top_axis = true;
    if (keyword(line, "todayMarker", false)) return true;
    if (keyword(line, "excludes", false))
        return add_tokens(arena, mermaid_rest(line, 8), g->excludes, &g->exclude_count);
    if (keyword(line, "includes", false))
        return add_tokens(arena, mermaid_rest(line, 8), g->includes, &g->include_count);
    if (keyword(line, "weekday", false)) {
        i32 d = day_index(mermaid_rest(line, 7));
        if (d >= 0) return g->weekday = d, true;
    }
    if (keyword(line, "weekend", false)) {
        Str day = mermaid_rest(line, 7);
        if (str_eq_ci(day, "friday")) return g->weekend = 5, true;
        if (str_eq_ci(day, "saturday")) return g->weekend = 6, true;
    }
    if (keyword(line, "section", false)) {
        g->section = mermaid_label(arena, mermaid_rest(line, 7));
        return true;
    }
    if (keyword(line, "click", false)) return mermaid_rest(line, 5).len > 0;
    return read_task(arena, g, line);
}

// --- the time axis --------------------------------------------------------------------------

typedef enum Unit { U_MS, U_SECOND, U_MINUTE, U_HOUR, U_DAY, U_WEEK, U_MONTH, U_YEAR } Unit;

static const struct {
    Unit unit;
    i64 step;
    f64 duration;
} k_intervals[] = {
    {U_SECOND, 1, 1e3},    {U_SECOND, 5, 5e3},     {U_SECOND, 15, 15e3}, {U_SECOND, 30, 30e3},
    {U_MINUTE, 1, 6e4},    {U_MINUTE, 5, 3e5},     {U_MINUTE, 15, 9e5},  {U_MINUTE, 30, 1.8e6},
    {U_HOUR, 1, 3.6e6},    {U_HOUR, 3, 1.08e7},    {U_HOUR, 6, 2.16e7},  {U_HOUR, 12, 4.32e7},
    {U_DAY, 1, 8.64e7},    {U_DAY, 2, 1.728e8},    {U_WEEK, 1, 6.048e8}, {U_MONTH, 1, 2.592e9},
    {U_MONTH, 3, 7.776e9}, {U_YEAR, 1, 3.1536e10},
};

// d3-array's tickStep.
static f64 tick_step(f64 start, f64 stop, f64 count) {
    f64 step = fabs(stop - start) / MAX(0, count);
    if (!(step > 0) || !isfinite(step)) return 0;
    f64 power = floor(log10(step)), error = step / pow(10, power);
    f64 factor = error >= sqrt(50) ? 10 : error >= sqrt(10) ? 5 : error >= sqrt(2) ? 2 : 1;
    return power >= 0 ? factor * pow(10, power) : factor / pow(10, -power);
}

// The start of the unit a time is in (a week starting on `weekday`).
static Ms unit_floor(Ms t, Unit u, i32 weekday) {
    Civil c = civil_of(t);
    switch (u) {
    case U_MS:
        return t;
    case U_SECOND:
        return floor_div(t, MS_SECOND) * MS_SECOND;
    case U_MINUTE:
        return floor_div(t, MS_MINUTE) * MS_MINUTE;
    case U_HOUR:
        return floor_div(t, MS_HOUR) * MS_HOUR;
    case U_DAY:
        return floor_div(t, MS_DAY) * MS_DAY;
    case U_WEEK: {
        Ms day = floor_div(t, MS_DAY) * MS_DAY;
        return day - ((weekday_of(day) - weekday + 7) % 7) * MS_DAY;
    }
    case U_MONTH:
        return days_from_civil(c.year, c.month, 1) * MS_DAY;
    case U_YEAR:
        return days_from_civil(c.year, 1, 1) * MS_DAY;
    }
    return t;
}

static Ms unit_next(Ms t, Unit u) {
    Civil c = civil_of(t);
    switch (u) {
    case U_MS:
        return t + 1;
    case U_SECOND:
        return t + MS_SECOND;
    case U_MINUTE:
        return t + MS_MINUTE;
    case U_HOUR:
        return t + MS_HOUR;
    case U_DAY:
        return t + MS_DAY;
    case U_WEEK:
        return t + 7 * MS_DAY;
    case U_MONTH:
        return days_from_civil(c.year + (c.month == 12), c.month % 12 + 1, 1) * MS_DAY;
    case U_YEAR:
        return days_from_civil(c.year + 1, 1, 1) * MS_DAY;
    }
    return t + 1;
}

// Whether a unit's start is one of every `step`, as d3's interval.every filters them.
static bool every(Ms t, Unit u, i64 step, i32 weekday) {
    if (step <= 1) return true;
    Civil c = civil_of(t);
    switch (u) {
    case U_MS:
        return t % step == 0;
    case U_SECOND:
        return c.second % step == 0;
    case U_MINUTE:
        return c.minute % step == 0;
    case U_HOUR:
        return c.hour % step == 0;
    case U_DAY:
        return (c.day - 1) % step == 0;
    case U_WEEK: {
        // Weeks counted from 1970-01-01, a Thursday: the first boundary after it.
        i64 first = (weekday - 4 + 7) % 7;
        if (!first) first = 7;
        i64 count = floor_div(floor_div(t, MS_DAY) - first, 7) + 1;
        return ((count % step) + step) % step == 0;
    }
    case U_MONTH:
        return (c.month - 1) % step == 0;
    case U_YEAR:
        return c.year % step == 0;
    }
    return true;
}

// The ticks from lo to hi (both included) of one in `step` units: their count, at most `cap`.
static u32 unit_ticks(Ms lo, Ms hi, Unit u, i64 step, i32 weekday, Ms *out, u32 cap) {
    u32 n = 0;
    if (u == U_MS) {
        i64 k = MAX(step, 1);
        for (Ms t = floor_div(lo + k - 1, k) * k; t <= hi && n < cap; t += k) out[n++] = t;
        return n;
    }
    Ms t = unit_floor(lo, u, weekday);
    if (t < lo) t = unit_next(t, u);
    for (u32 guard = 0; t <= hi && n < cap && guard < 4000000; guard++, t = unit_next(t, u))
        if (every(t, u, step, weekday)) out[n++] = t;
    return n;
}

// d3's ticks for a time scale: the interval nearest to the span over `count`.
static u32 auto_ticks(Ms lo, Ms hi, u32 count, Ms *out) {
    f64 target = (f64)(hi - lo) / count;
    usize i = 0;
    while (i < ARRAY_LEN(k_intervals) && k_intervals[i].duration <= target) i++;
    if (i == ARRAY_LEN(k_intervals)) {
        f64 years = tick_step((f64)lo / 3.1536e10, (f64)hi / 3.1536e10, count);
        return unit_ticks(lo, hi, U_YEAR, (i64)MAX(1, floor(years)), 0, out, MAX_TICKS);
    }
    if (i == 0)
        return unit_ticks(lo, hi, U_MS, (i64)MAX(1, floor(tick_step((f64)lo, (f64)hi, count))), 0,
                          out, MAX_TICKS);
    if (target / k_intervals[i - 1].duration < k_intervals[i].duration / target) i--;
    return unit_ticks(lo, hi, k_intervals[i].unit, k_intervals[i].step, 0, out, MAX_TICKS);
}

// tickInterval as Mermaid reads it: ([1-9][0-9]*)(millisecond|...|month); false otherwise or
// when it would make more than MAX_TICKS ticks.
static bool given_ticks(const Gantt *g, Ms lo, Ms hi, Ms *out, u32 *count) {
    static const struct {
        const char *name;
        Unit unit;
        f64 ms;
    } k_units[] = {{"millisecond", U_MS, 1},   {"second", U_SECOND, 1e3}, {"minute", U_MINUTE, 6e4},
                   {"hour", U_HOUR, 3.6e6},    {"day", U_DAY, 8.64e7},    {"week", U_WEEK, 6.048e8},
                   {"month", U_MONTH, 2.592e9}};
    Str t = g->tick_interval;
    usize n = 0;
    while (n < t.len && t.ptr[n] >= '0' && t.ptr[n] <= '9') n++;
    if (!n || t.ptr[0] == '0' || n > 9) return false;
    f64 step;
    mermaid_number(str_sub(t, 0, n), &step);
    Str name = str_sub(t, n, t.len);
    for (usize i = 0; i < ARRAY_LEN(k_units); i++) {
        if (!str_eq(name, str_from_cstr(k_units[i].name))) continue;
        if (ceil((f64)(hi - lo) / (step * k_units[i].ms)) > MAX_TICKS) return false;
        *count = unit_ticks(lo, hi, k_units[i].unit, (i64)step, g->weekday, out, MAX_TICKS);
        return true;
    }
    return false;
}

static const char *const k_short_days[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};

static void pad_num(Buf *b, i64 v, char pad, u32 width) {
    char tmp[32];
    int n = pad == '-'   ? snprintf(tmp, sizeof tmp, "%lld", (long long)v)
            : pad == '_' ? snprintf(tmp, sizeof tmp, "%*lld", (int)width, (long long)v)
                         : snprintf(tmp, sizeof tmp, "%0*lld", (int)width, (long long)v);
    put(b, tmp, (usize)MAX(n, 0));
}

static i32 iso_week(Ms t) {
    Civil c = civil_of(t);
    i32 iso = weekday_of(t) ? weekday_of(t) : 7, yday = day_of_year(c) + 1;
    i32 week = (yday - iso + 10) / 7;
    if (week < 1) {
        i64 y = c.year - 1;
        i32 jan1 = weekday_of(days_from_civil(y, 1, 1) * MS_DAY);
        bool long_year = jan1 == 4 || (leap(y) && jan1 == 3);
        return long_year ? 53 : 52;
    }
    i32 jan1 = weekday_of(days_from_civil(c.year, 1, 1) * MS_DAY);
    bool long_year = jan1 == 4 || (leap(c.year) && jan1 == 3);
    return week > (long_year ? 53 : 52) ? 1 : week;
}

static void format_d3(Buf *b, Str f, Ms t);

// One of d3's directives, with its padding flag.
static void directive(Buf *b, char d, char pad, Ms t) {
    Civil c = civil_of(t);
    i32 wd = weekday_of(t), yday = day_of_year(c);
    char p = pad ? pad : '0';
    switch (d) {
    case 'a':
        put_str(b, k_short_days[wd]);
        break;
    case 'A':
        put_str(b, k_days[wd]);
        break;
    case 'b':
        put(b, k_months[c.month - 1], 3);
        break;
    case 'B':
        put_str(b, k_months[c.month - 1]);
        break;
    case 'c':
        format_d3(b, S("%x, %X"), t);
        break;
    case 'd':
        pad_num(b, c.day, p, 2);
        break;
    case 'e':
        pad_num(b, c.day, pad ? pad : '_', 2);
        break;
    case 'f':
        pad_num(b, (i64)c.ms * 1000, p, 6);
        break;
    case 'H':
        pad_num(b, c.hour, p, 2);
        break;
    case 'I':
        pad_num(b, c.hour % 12 ? c.hour % 12 : 12, p, 2);
        break;
    case 'j':
        pad_num(b, yday + 1, p, 3);
        break;
    case 'L':
        pad_num(b, c.ms, p, 3);
        break;
    case 'm':
        pad_num(b, c.month, p, 2);
        break;
    case 'M':
        pad_num(b, c.minute, p, 2);
        break;
    case 'p':
        put_str(b, c.hour < 12 ? "AM" : "PM");
        break;
    case 'q':
        pad_num(b, (c.month - 1) / 3 + 1, '-', 1);
        break;
    case 'Q':
        pad_num(b, t, '-', 1);
        break;
    case 's':
        pad_num(b, floor_div(t, MS_SECOND), '-', 1);
        break;
    case 'S':
        pad_num(b, c.second, p, 2);
        break;
    case 'u':
        pad_num(b, wd ? wd : 7, '-', 1);
        break;
    case 'U':
        pad_num(b, (yday + 7 - wd) / 7, p, 2);
        break;
    case 'V':
        pad_num(b, iso_week(t), p, 2);
        break;
    case 'w':
        pad_num(b, wd, '-', 1);
        break;
    case 'W':
        pad_num(b, (yday + 7 - (wd + 6) % 7) / 7, p, 2);
        break;
    case 'x':
        format_d3(b, S("%-m/%-d/%Y"), t);
        break;
    case 'X':
        format_d3(b, S("%-I:%M:%S %p"), t);
        break;
    case 'y':
        pad_num(b, c.year % 100, p, 2);
        break;
    case 'Y':
        pad_num(b, c.year, p, 4);
        break;
    case 'Z':
        put_str(b, "+0000");
        break;
    default:
        put(b, &d, 1);
        break; // %% and what d3 does not know: the character itself
    }
}

// A time written with d3's timeFormat (in UTC).
static void format_d3(Buf *b, Str f, Ms t) {
    for (usize i = 0; i < f.len; i++) {
        if (f.ptr[i] != '%' || i + 1 >= f.len) {
            put(b, f.ptr + i, 1);
            continue;
        }
        char pad = 0, d = f.ptr[++i];
        if ((d == '-' || d == '_' || d == '0') && i + 1 < f.len) pad = d, d = f.ptr[++i];
        directive(b, d, pad, t);
    }
}

// --- drawing --------------------------------------------------------------------------------

typedef struct Layout {
    Ms lo, hi;
    f32 left, plot_w, row_h, bar_h, rows_h;
    f32 inset; // between each end of the axis and the time drawn there
} Layout;

static f32 time_x(const Layout *l, Ms t) {
    if (l->hi == l->lo) return l->left + roundf(l->plot_w * 0.5f);
    f32 span = l->plot_w - 2 * l->inset;
    return l->left + l->inset + roundf((f32)((f64)(t - l->lo) / (f64)(l->hi - l->lo)) * span);
}

// Half the width of a milestone's diamond.
static f32 milestone_r(const Layout *l) {
    return l->bar_h * 0.55f;
}

typedef struct TaskPaint {
    MermaidPaint fill, stroke;
    f32 width;
} TaskPaint;

static TaskPaint task_paint(const Task *t, f32 thin) {
    TaskPaint p = {mermaid_paint(MERMAID_TONE_NODE), mermaid_paint(MERMAID_TONE_EDGE), thin};
    if (t->active)
        p.fill = mermaid_paint_alpha(MERMAID_TONE_WARN, 0.35f),
        p.stroke = mermaid_paint(MERMAID_TONE_WARN);
    else if (t->done)
        p.fill = mermaid_paint_alpha(MERMAID_TONE_GOOD, 0.35f),
        p.stroke = mermaid_paint(MERMAID_TONE_GOOD);
    else if (t->crit)
        p.fill = mermaid_paint_alpha(MERMAID_TONE_BAD, 0.4f);
    if (t->crit) p.stroke = mermaid_paint(MERMAID_TONE_BAD), p.width = thin * 2;
    return p;
}

// The axis format, or Mermaid's default for the date format.
static Str axis_format(const Gantt *g) {
    if (g->axis_format.len) return g->axis_format;
    return str_eq(str_trim(g->date_format), S("D")) ? S("%d") : S("%Y-%m-%d");
}

static void draw_axis(MermaidScene *s, const Gantt *g, const Layout *l, const Ms *ticks, u32 count,
                      f32 y, bool top) {
    MermaidMetrics m = s->m;
    Str format = axis_format(g);
    MermaidPaint dim = mermaid_paint(MERMAID_TONE_DIM);
    for (u32 i = 0; i < count; i++) {
        Buf b = {0};
        format_d3(&b, format, ticks[i]);
        Str label = str_dup(s->arena, (Str){b.data, b.len});
        f32 x = time_x(l, ticks[i]);
        mermaid_text(s, x, top ? y - m.line_h : y, label, MERMAID_CENTER, 0, dim);
    }
}

// Whether the labels of the ticks stand apart, a column at least between them.
static bool ticks_fit(MermaidScene *s, const Gantt *g, const Layout *l, const Ms *ticks,
                      u32 count) {
    f32 last_right = -INFINITY;
    for (u32 i = 0; i < count; i++) {
        Buf b = {0};
        format_d3(&b, axis_format(g), ticks[i]);
        f32 w = mermaid_text_width(s->m, (Str){b.data, b.len}), x = time_x(l, ticks[i]);
        if (x - w * 0.5f < last_right + s->m.cell_w) return false;
        last_right = x + w * 0.5f;
    }
    return true;
}

static void draw_task(MermaidScene *s, const Layout *l, const Task *t, f32 thin) {
    f32 y = (f32)t->row * l->row_h + (l->row_h - l->bar_h) * 0.5f;
    f32 x0 = time_x(l, t->start), x1 = time_x(l, t->has_render_end ? t->render_end : t->end);
    TaskPaint p = task_paint(t, thin);
    if (t->milestone) {
        f32 cx = (x0 + time_x(l, t->end)) * 0.5f, r = milestone_r(l), cy = y + l->bar_h * 0.5f;
        MermaidPoint d[4] = {{cx, cy - r}, {cx + r, cy}, {cx, cy + r}, {cx - r, cy}};
        mermaid_polygon(s, d, 4, mermaid_paint(MERMAID_TONE_PAGE), mermaid_paint(MERMAID_TONE_NONE),
                        0);
        mermaid_polygon(s, d, 4, p.fill, p.stroke, p.width);
        x0 = cx - l->bar_h * 0.5f, x1 = cx + l->bar_h * 0.5f;
    } else {
        mermaid_rect(s, x0, y, x1 - x0, l->bar_h, mermaid_paint(MERMAID_TONE_PAGE),
                     mermaid_paint(MERMAID_TONE_NONE), 0, 3);
        mermaid_rect(s, x0, y, x1 - x0, l->bar_h, p.fill, p.stroke, p.width, 3);
    }
}

// A task's name: inside its bar when it fits, else after it, or before it when it would run
// off the chart.
static void draw_task_name(MermaidScene *s, const Layout *l, const Task *t) {
    MermaidMetrics m = s->m;
    f32 y = (f32)t->row * l->row_h + (l->row_h - m.line_h) * 0.5f;
    f32 x0 = time_x(l, t->start), x1 = time_x(l, t->has_render_end ? t->render_end : t->end);
    if (t->milestone) {
        f32 cx = (x0 + time_x(l, t->end)) * 0.5f;
        x0 = cx - l->bar_h * 0.5f, x1 = cx + l->bar_h * 0.5f;
    }
    Str first[1];
    mermaid_label_lines(t->name, first, 1);
    f32 w = mermaid_text_width(m, first[0]), pad = m.cell_w * 0.6f;
    MermaidPaint text = mermaid_paint(MERMAID_TONE_TEXT);
    if (w + pad <= x1 - x0)
        mermaid_text(s, (x0 + x1) * 0.5f, y, first[0], MERMAID_CENTER, 0, text);
    else if (x1 + pad + w > l->left + l->plot_w + l->left * 0.5f)
        mermaid_text(s, x0 - pad, y, first[0], MERMAID_RIGHT, 0, text);
    else
        mermaid_text(s, x1 + pad, y, first[0], MERMAID_LEFT, 0, text);
}

static void draw_chart(MermaidScene *s, Gantt *g) {
    MermaidMetrics m = s->m;
    f32 thin = MAX(1, roundf(m.line_h / 13));
    Layout l = {0};
    l.bar_h = roundf(m.line_h * 1.25f);
    l.row_h = l.bar_h + roundf(m.line_h * 0.35f);
    l.plot_w = roundf(m.cell_w * 96);
    // Sections in the order their first tasks come: Mermaid's categories.
    Str cats[MAX_TASKS];
    u32 cat_rows[MAX_TASKS], cat_count = 0, rows = 0;
    bool any = false;
    for (u32 i = 0; i < g->task_count; i++) {
        Task *t = &g->tasks[i];
        l.lo = any ? MIN(l.lo, t->start) : t->start;
        l.hi = any ? MAX(l.hi, t->end) : t->end;
        any = true;
        if (t->vert) {
            t->row = -1;
            continue;
        }
        t->row = (i32)rows++;
        u32 c = 0;
        while (c < cat_count && !str_eq(cats[c], t->section)) c++;
        if (c == cat_count) cats[cat_count] = t->section, cat_rows[cat_count++] = 0;
        cat_rows[c]++;
    }
    f32 widest = 0;
    for (u32 c = 0; c < cat_count; c++) widest = MAX(widest, mermaid_label_size(m, cats[c]).w);
    l.left = roundf(MAX(m.cell_w * 8, widest + m.cell_w * 2));
    l.rows_h = (f32)rows * l.row_h;
    f32 right = l.left + l.plot_w;
    // A diamond is wider than its milestone's time: so that one on the first or last day stays
    // over the axis, the times then start and end as far in as a diamond and its outline reach.
    for (u32 i = 0; i < g->task_count; i++)
        if (g->tasks[i].milestone && g->tasks[i].row >= 0)
            l.inset = ceilf(milestone_r(&l) + thin * 2);

    // The bands of the rows, in the shade of their section.
    MermaidPaint none = mermaid_paint(MERMAID_TONE_NONE);
    for (u32 i = 0; i < g->task_count; i++) {
        const Task *t = &g->tasks[i];
        if (t->row < 0) continue;
        u32 c = 0;
        while (!str_eq(cats[c], t->section)) c++;
        MermaidPaint band = c % 2 ? mermaid_paint_alpha(MERMAID_TONE_GROUP, 0.35f)
                                  : mermaid_paint(MERMAID_TONE_GROUP);
        mermaid_rect(s, 0, (f32)t->row * l.row_h, right + m.cell_w, l.row_h, band, none, 0, 0);
    }
    // The excluded days, shaded across the rows, when the span is not over five years.
    if ((g->exclude_count || g->include_count) && l.hi - l.lo <= 5 * 366 * MS_DAY) {
        Ms run = 0;
        bool in_run = false;
        for (Ms d = l.lo; d <= l.hi + MS_DAY; d += MS_DAY) {
            bool ex = d <= l.hi && g->exclude_count && excluded(g, d);
            if (ex && !in_run) run = unit_floor(d, U_DAY, 0), in_run = true;
            if (!ex && in_run) {
                Ms end = unit_floor(d - MS_DAY, U_DAY, 0) + MS_DAY - 1;
                f32 x0 = time_x(&l, run), x1 = time_x(&l, end);
                mermaid_rect(s, x0, 0, x1 - x0, l.rows_h,
                             mermaid_paint_alpha(MERMAID_TONE_GRID, 0.6f), none, 0, 0);
                in_run = false;
            }
        }
    }
    // The grid and the axis.
    Ms *ticks = arena_alloc_n(s->arena, Ms, MAX_TICKS);
    u32 tick_count = 0;
    if (!given_ticks(g, l.lo, l.hi, ticks, &tick_count)) {
        // d3 asks for ten ticks; fewer here when their labels would run into one another.
        for (u32 want = 10; want >= 2; want--) {
            tick_count = auto_ticks(l.lo, l.hi, want, ticks);
            if (ticks_fit(s, g, &l, ticks, tick_count)) break;
        }
    }
    MermaidPaint grid = mermaid_paint(MERMAID_TONE_GRID);
    f32 top = g->top_axis ? -m.line_h * 0.5f : 0, bottom = l.rows_h + m.line_h * 0.5f;
    for (u32 i = 0; i < tick_count; i++) {
        f32 x = time_x(&l, ticks[i]);
        mermaid_segment(s, x, top, x, bottom, grid, thin, MERMAID_DASH_NONE);
    }
    mermaid_segment(s, l.left, bottom, right, bottom, mermaid_paint(MERMAID_TONE_DIM), thin,
                    MERMAID_DASH_NONE);
    draw_axis(s, g, &l, ticks, tick_count, bottom + m.line_h * 0.25f, false);
    if (g->top_axis) {
        mermaid_segment(s, l.left, top, right, top, mermaid_paint(MERMAID_TONE_DIM), thin,
                        MERMAID_DASH_NONE);
        draw_axis(s, g, &l, ticks, tick_count, top - m.line_h * 0.25f, true);
    }
    for (u32 i = 0; i < g->task_count; i++)
        if (g->tasks[i].row >= 0) draw_task(s, &l, &g->tasks[i], thin);
    // Vert markers: a line across the rows, the name under the axis.
    for (u32 i = 0; i < g->task_count; i++) {
        const Task *t = &g->tasks[i];
        if (t->row >= 0) continue;
        f32 x = time_x(&l, t->start);
        mermaid_segment(s, x, top - m.line_h * 0.5f, x, bottom + m.line_h * 1.5f,
                        mermaid_paint(MERMAID_TONE_BAD), thin * 2, MERMAID_DASH_NONE);
        Str first[1];
        mermaid_label_lines(t->name, first, 1);
        mermaid_text(s, x, bottom + m.line_h * 1.6f, first[0], MERMAID_CENTER, 0,
                     mermaid_paint(MERMAID_TONE_TEXT));
    }
    for (u32 i = 0; i < g->task_count; i++)
        if (g->tasks[i].row >= 0) draw_task_name(s, &l, &g->tasks[i]);
    // Section names, centred on the rows their tasks take, counted as Mermaid counts them.
    f32 y = 0;
    for (u32 c = 0; c < cat_count; c++) {
        f32 h = (f32)cat_rows[c] * l.row_h;
        mermaid_label_at(s, m.cell_w, y + h * 0.5f, cats[c], MERMAID_LEFT, MERMAID_BOLD,
                         mermaid_paint(MERMAID_TONE_TEXT));
        y += h;
    }
}

bool mermaid_draw_gantt(MermaidScene *s, const MermaidSource *src) {
    if (src->head.len) return false; // mutate: ignore: an empty scene is refused
    Gantt *g = arena_alloc(s->arena, Gantt);
    *g = (Gantt){
        .title = src->title, .date_format = S("YYYY-MM-DD"), .weekend = 6, .checks = DAY_CHECKS};
    for (u32 i = 0; i < src->count; i++)
        if (!read_line(s->arena, g, src->lines[i].text))
            return false;             // mutate: ignore: an empty scene is refused
    if (!g->task_count) return false; // mutate: ignore: an empty scene is refused
    // Mermaid's passes: each schedules what it can of every task, ten more at most.
    for (u32 pass = 0; pass < 11 && !g->failed; pass++) {
        for (u32 i = 0; i < g->task_count && !g->failed; i++) compile_task(g, &g->tasks[i]);
        if (all_processed(g)) break;
    }
    if (g->failed || !all_processed(g)) return false; // mutate: ignore: an empty scene is refused
    draw_chart(s, g);
    mermaid_finish(s, g->title);
    return true;
}
