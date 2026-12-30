// app/script: scripted input and application tests, as main.c's loop runs them. What main.c
// and script.c share, and nothing else includes.
//
// main.c reads the file, calls script_test_header for a test, and then once in every turn of
// its loop asks script_waits whether the script has to wait and, when it does not, has
// script_step run the next command. A command becomes the events the window system would
// have made, handed to app_handle_event, so that the whole input path runs.
#ifndef WYE_APP_SCRIPT_H
#define WYE_APP_SCRIPT_H

#include "app/app.h"

typedef struct Script {
    char *text;
    usize pos;
    const char *file;
    u32 line;  // of the command being run
    bool test; // --test: controlled clock, settles after each command
    u64 wait_until_ns;
    u64 expect_until_ns;  // real time, for wait-for
    char expect[128];     // text waited for, until expect_until_ns
    char wait_file[512];  // a file waited for, until expect_until_ns
    bool expect_debug;    // in the debugger's state rather than in the active file
    bool expect_db;       // in the data sources' state
    bool expect_docker;   // in the Containers tab's state
    bool expect_podman;   // in the Podman tab's state
    bool expect_kube;     // in the Kubernetes tab's state
    bool expect_browser;  // in the state of the agents' browsers
    bool expect_voice;    // in voice input's state
    bool expect_record;   // in the state of screen recording
    bool expect_tests;    // in the summary of the last test run
    bool expect_lsp;      // in what the language servers said of the active text
    bool expect_coverage; // in the coverage loaded: its summary and its reports
    bool expect_python;   // in the Python console
    bool expect_notebook; // in the notebook's state: kernel, cells, outputs, input
    bool expect_data;     // in the table of a Python value, in the dock
    char shot[512];       // screenshot to take after the next frame
    bool active;
    bool settling, no_settle;
    u32 settle_frames, settle_animated; // frames waited, and those of them of an animation
    u64 settle_until_ns;                // real time
    int exit_status;                    // what the process ends with: the first that was not 0
} Script;

// What a test's header asked of the window and of the tabs it starts with.
typedef struct TestSetup {
    int width, height;
    char open[8][512];
    u32 open_count;
} TestSetup;

// main.c: an event of the window system, or one a script made, given to whatever takes it.
// app_handle_event also lets an agent being followed know that the person did something.
void app_dispatch_event(App *app, const Event *ev);
void app_handle_event(App *app, const Event *ev);

// The next line of the script, without its line break; false at the end.
bool script_line(Script *s, Str *out);
// A test's header, up to its "---": the project, the settings and the window it asks for.
// False (after saying why) when it is malformed.
bool script_test_header(Script *s, Options *opt, TestSetup *setup);
// From now on the script waits until the application has nothing left to do.
void script_settle(Script *s);
// Whether the script has to wait before its next command: for the application to settle, for
// a text or a file it waits for, for a screenshot, for time to pass.
bool script_waits(App *app, Script *s, bool animating);
// Runs the next command; false when there is none left.
bool script_step(App *app, Script *s);
// A malformed script: says why, and the process ends with status 2.
void script_error(App *app, Script *s, const char *fmt, ...) WYE_PRINTF(3, 4);

#endif
