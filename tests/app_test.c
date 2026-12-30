// wye_app_test: runs the application tests, tests/app/<area>/<name>.wye
// (documentation/testing.md).
//
//   wye_app_test --wye PATH --tests DIR --work DIR [--jobs N] [--timeout S]
//                [--tag TAG]... [--all] [FILTER...]
//
// Each test gets a folder of its own under --work: a copy of its fixture as the project,
// an empty configuration folder, the output of the run. Tests run in parallel, each its own
// process (wye --test FILE --no-lsp PROJECT, hidden). A test passes when the process exits
// with 0 within the timeout; its folder is then removed. A failed test leaves its folder and
// prints its output and the command that runs it again.
//
// Header lines the runner reads: `project NAME` (tests/app/fixtures/NAME is copied),
// `tags WORD...`, `exits N` (the status that passes, for tests of the harness itself), and
// `model`: the runner then starts one tests/fake_model (found beside --wye) for the whole run
// and gives its address to every test as WYE_TEST_MODEL; `git`: the copy of the fixture is made
// a git repository, everything in it committed on "main"; `github`: as `git`, and the runner
// starts a tests/fake_github for that test alone (its state changes with what a test does),
// gives its address as WYE_TEST_GITHUB ("@GITHUB@" in the settings) and a placeholder token as
// GH_TOKEN, makes "origin" the repository the stand-in serves (acme/widgets) and has git fetch
// that address from the project itself, so nothing reaches a network; the requests it got are
// in .git/fake-github.log; `gitlab` and `bitbucket`: the same with tests/fake_gitlab or
// tests/fake_bitbucket, "origin" on gitlab.com or bitbucket.org, the placeholder token as
// GITLAB_TOKEN or BITBUCKET_TOKEN, and the address still as WYE_TEST_GITHUB; `signed-out`:
// as `git`, with "origin" a repository of the service
// and nothing to answer for it, as on a machine where `gh` was never signed in (a test's
// window looks for no token of the person's); `kube NAME`: FAKE_KUBE_SCENARIO names
// tests/data/kube/NAME.json, the cluster tests/fake_kube plays ("@BIN@/fake_kube" as
// "kubernetes": {"kubectl": …}); `browser NAME`: WYE_FAKE_BROWSER_SCENARIO names
// tests/data/browser/NAME.json, the pages tests/fake_browser plays ("@BIN@/fake_browser" as
// "ai": {"browser": {"program": …}}); `docker NAME`: the runner starts a tests/fake_docker for that
// test alone, on a socket in its folder, with tests/data/docker/NAME.json, and gives it as
// DOCKER_HOST; `podman NAME`: the runner puts a `podman`, a link to tests/fake_docker, in a folder
// first on the PATH, with FAKE_PODMAN_SCENARIO naming tests/data/docker/NAME.json, and unsets
// CONTAINER_HOST and XDG_RUNTIME_DIR, so the Podman tab asks that program and it serves the
// scenario as `podman system service`; `lsp`: the editor runs without --no-lsp, so the language
// servers its settings name start (tests/fake_lsp as "@BIN@/fake_lsp"). Every test also gets
// WYE_TEST_BIN,
// the folder of the editor and of the stand-ins built beside it ("@BIN@" in its settings). Tests
// tagged `screenshot` run only with --tag screenshot (they write pictures under build/); tests
// tagged `slow` run only with --tag slow or --all; `macos` only on macOS; `needs-emoji-font` only
// where a colour emoji font is installed. FILTER words select the tests whose name contains one of
// them.
#include "base/base.h"
#include "platform/os.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define MAX_TESTS 2048
#define GITHUB_REMOTE "https://github.com/acme/widgets.git"

// A scripted hosting service a test may have, named by its header line.
typedef struct Forge {
    const char *header; // "github": also the stand-in, tests/fake_github
    const char *remote; // the repository it serves, acme/widgets
    const char *token;  // the variable the placeholder token goes in
    // Where its pull request N keeps its commits; Bitbucket's are on the branch, named in
    // fixtures/NAME.pulls/branches as "N BRANCH" lines.
    const char *pull_ref;
} Forge;

static const Forge k_forges[] = {
    {"github", GITHUB_REMOTE, "GH_TOKEN", "refs/pull/%s/head"},
    {"gitlab", "https://gitlab.com/acme/widgets.git", "GITLAB_TOKEN",
     "refs/merge-requests/%s/head"},
    {"bitbucket", "https://bitbucket.org/acme/widgets.git", "BITBUCKET_TOKEN", NULL},
};

typedef struct AppTest {
    char file[1024];    // the .wye file
    char name[512];     // its path under --tests, without .wye
    char project[128];  // fixture name; empty for an empty project
    char tags[256];     // space separated
    int exits;          // the exit status that passes: 0, or what a test of the harness expects
    bool model;         // it talks to the scripted model
    bool lsp;           // language servers run: the ones its settings name ("@BIN@/fake_lsp")
    bool git;           // its project is made a repository
    const Forge *forge; // the scripted hosting service of its own, or NULL
    bool signed_out;    // "origin" names a repository of the service, which nothing answers for
    pid_t forge_pid;
    char history[256]; // a file of it committed again in parts of different ages (make_history)
    char stash[256];   // a file of it changed and stashed, after the commit; empty for none
    char kube[128];    // the scenario of tests/fake_kube, under tests/data/kube; empty for none
    char docker[128];  // the scenario of tests/fake_docker, under tests/data/docker; empty: none
    pid_t docker_pid;
    char docker_dir[64]; // a short folder in /tmp for its socket: a socket's path is short
    char browser[128];   // the pages tests/fake_browser plays; empty for none
    char podman[128];    // the scenario `podman system service` serves; empty for none
    char podman_dir[64]; // the folder of the `podman` link, first on the PATH
    // "repo FOLDER FIXTURE BRANCH": a second repository beside the project; empty for none.
    char repo[3][128];
    char work[1024]; // its folder under --work
    pid_t pid;
    u64 started_ns;
    bool done, passed, timed_out;
    int status;
} AppTest;

static AppTest g_tests[MAX_TESTS];
static u32 g_count;
static const char *g_tests_dir, *g_work_dir, *g_wye;

static bool has_tag(const AppTest *t, const char *tag) {
    usize n = strlen(tag);
    for (const char *p = t->tags; (p = strstr(p, tag)) != NULL; p += n)
        if ((p == t->tags || p[-1] == ' ') && (p[n] == 0 || p[n] == ' ')) return true;
    return false;
}

// Reads `project` and `tags` from the header, up to the line `---`.
static void read_header(AppTest *t) {
    FILE *f = fopen(t->file, "r");
    if (!f) return;
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strcmp(line, "---")) break;
        if (!strncmp(line, "project ", 8)) snprintf(t->project, sizeof t->project, "%s", line + 8);
        if (!strncmp(line, "tags ", 5)) snprintf(t->tags, sizeof t->tags, "%s", line + 5);
        if (!strncmp(line, "exits ", 6)) t->exits = atoi(line + 6);
        if (!strcmp(line, "model")) t->model = true;
        if (!strcmp(line, "lsp")) t->lsp = true;
        if (!strcmp(line, "git")) t->git = true;
        for (usize i = 0; i < ARRAY_LEN(k_forges); i++)
            if (!strcmp(line, k_forges[i].header)) t->git = true, t->forge = &k_forges[i];
        if (!strcmp(line, "signed-out")) t->git = t->signed_out = true;
        if (!strncmp(line, "kube ", 5)) snprintf(t->kube, sizeof t->kube, "%s", line + 5);
        if (!strncmp(line, "docker ", 7)) snprintf(t->docker, sizeof t->docker, "%s", line + 7);
        if (!strncmp(line, "browser ", 8)) snprintf(t->browser, sizeof t->browser, "%s", line + 8);
        if (!strncmp(line, "podman ", 7)) snprintf(t->podman, sizeof t->podman, "%s", line + 7);
        if (!strncmp(line, "repo ", 5) &&
            sscanf(line + 5, "%127s %127s %127s", t->repo[0], t->repo[1], t->repo[2]) != 3)
            t->repo[0][0] = 0;
        if (!strncmp(line, "history ", 8)) {
            snprintf(t->history, sizeof t->history, "%s", line + 8);
            t->git = true;
        }
        if (!strncmp(line, "stash ", 6)) {
            snprintf(t->stash, sizeof t->stash, "%s", line + 6);
            t->git = true;
        }
    }
    fclose(f);
}

static void find_tests(const char *dir, const char *rel) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        char path[1024], sub[512];
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        snprintf(sub, sizeof sub, "%s%s%s", rel, rel[0] ? "/" : "", e->d_name);
        struct stat st;
        if (stat(path, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            // Fixtures and golden images are data, not tests.
            if (strcmp(e->d_name, "fixtures") && strcmp(e->d_name, "golden")) find_tests(path, sub);
            continue;
        }
        usize n = strlen(sub);
        if (n < 5 || strcmp(sub + n - 4, ".wye") || g_count == MAX_TESTS) continue;
        AppTest *t = &g_tests[g_count++];
        memset(t, 0, sizeof *t);
        snprintf(t->file, sizeof t->file, "%s", path);
        snprintf(t->name, sizeof t->name, "%.*s", (int)(n - 4), sub);
        read_header(t);
    }
    closedir(d);
}

static int by_name(const void *a, const void *b) {
    return strcmp(((const AppTest *)a)->name, ((const AppTest *)b)->name);
}

// Removes a folder of the runner's own, under --work, with everything in it.
static void remove_tree(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        struct dirent *e;
        while (d && (e = readdir(d)) != NULL) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            char sub[2048];
            snprintf(sub, sizeof sub, "%s/%s", path, e->d_name);
            remove_tree(sub);
        }
        if (d) closedir(d);
        rmdir(path);
    } else {
        unlink(path);
    }
}

static void print_rerun(const AppTest *t) {
    printf("  rerun: %s --wye %s --tests %s --work %s %s\n", "wye_app_test", g_wye, g_tests_dir,
           g_work_dir, t->name);
    printf("  by hand: WYE_CONFIG_DIR=%s/config %s --test %s%s %s/project\n", t->work, g_wye,
           t->file, t->lsp ? "" : " --no-lsp", t->work);
}

// Runs git with these arguments in `dir`, its output thrown away. True when it succeeded.
static bool git_in(const char *dir, const char *const *args) {
    const char *argv[24] = {"git", "-C", dir};
    usize n = 3;
    for (; *args && n < ARRAY_LEN(argv) - 1; args++) argv[n++] = *args;
    argv[n] = NULL;
    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        int null = open("/dev/null", O_RDWR);
        if (null >= 0) {
            dup2(null, 1);
            dup2(null, 2);
        }
        execvp("git", (char *const *)argv);
        _exit(127);
    }
    int st;
    return waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

// git init, and one commit of everything, with an author of the test's own and none of the
// person's hooks or signing; the repository keeps them, for the commits the editor makes.
static bool make_repository(const char *dir) {
    return git_in(dir, (const char *const[]){"init", "--quiet", "-b", "main", NULL}) &&
           git_in(dir, (const char *const[]){"config", "user.name", "Wye Test", NULL}) &&
           git_in(dir,
                  (const char *const[]){"config", "user.email", "test@example.invalid", NULL}) &&
           git_in(dir, (const char *const[]){"config", "commit.gpgsign", "false", NULL}) &&
           git_in(dir, (const char *const[]){"config", "core.hooksPath", "/dev/null", NULL}) &&
           git_in(dir, (const char *const[]){"add", "-A", NULL}) &&
           git_in(dir, (const char *const[]){
                           "-c", "user.name=Wye Test", "-c", "user.email=test@example.invalid",
                           "-c", "commit.gpgsign=false", "-c", "core.hooksPath=/dev/null", "commit",
                           "--quiet", "-m", "fixture", NULL});
}

// Commits a file of the repository again in five parts, a fifth of its lines each from the top,
// the oldest first: each part by an author of its own and of another age for git_age.
static bool make_history(const char *dir, const char *file) {
    static const struct {
        const char *author, *date, *subject;
    } k_parts[] = {{"--author=Ada Lovelace <ada@example.invalid>", "--date=3 years ago", "Begin"},
                   {"--author=Bob Stone <bob@example.invalid>", "--date=5 months ago", "Go on"},
                   {"--author=Grace Hopper <grace@example.invalid>", "--date=2 weeks ago", "Fix"},
                   {"--author=Ada Lovelace <ada@example.invalid>", "--date=3 days ago", "Extend"},
                   {"--author=Bob Stone <bob@example.invalid>", "--date=1 hour ago", "Finish"}};
    enum { PARTS = ARRAY_LEN(k_parts) };
    char path[2048];
    snprintf(path, sizeof path, "%s/%s", dir, file);
    static char text[64 * 1024];
    FILE *f = fopen(path, "r");
    if (!f) return false;
    usize len = fread(text, 1, sizeof text, f), lines = 0;
    fclose(f);
    if (len == sizeof text) return false;
    for (usize i = 0; i < len; i++) lines += text[i] == '\n';
    // Without the commit that holds it whole, no line would be of a later one.
    bool ok = git_in(dir, (const char *const[]){"rm", "--quiet", "--cached", file, NULL}) &&
              git_in(dir, (const char *const[]){"commit", "--quiet", "-m", "Start over", NULL});
    for (usize part = 0; ok && part < PARTS; part++) {
        usize end = 0, want = lines * (part + 1) / PARTS;
        for (usize seen = 0; end < len && seen < want; end++) seen += text[end] == '\n';
        f = fopen(path, "w");
        if (!f) return false;
        ok = fwrite(text, 1, end, f) == end;
        ok = fclose(f) == 0 && ok && git_in(dir, (const char *const[]){"add", file, NULL}) &&
             git_in(dir,
                    (const char *const[]){"commit", "--quiet", k_parts[part].author,
                                          k_parts[part].date, "-m", k_parts[part].subject, NULL});
    }
    return ok;
}

// Adds the line "stashed" to a file of the repository and stashes that change, so that the
// file is as committed and the stash holds the line.
static bool make_stash(const char *dir, const char *file) {
    char path[2048];
    snprintf(path, sizeof path, "%s/%s", dir, file);
    FILE *f = fopen(path, "a");
    if (!f) return false;
    fputs("stashed\n", f);
    fclose(f);
    return git_in(dir, (const char *const[]){
                           "-c", "user.name=Wye Test", "-c", "user.email=test@example.invalid",
                           "-c", "commit.gpgsign=false", "-c", "core.hooksPath=/dev/null", "stash",
                           "push", "--quiet", "-m", "kept for later", NULL});
}

// The scripted hosting service of one test; its address in url. 0 when it cannot be started.
static pid_t start_forge(const AppTest *t, const char *project, char *url, usize cap) {
    char program[1200], port_file[1200], log[1300];
    snprintf(program, sizeof program, "%s", g_wye);
    char *slash = strrchr(program, '/');
    if (!slash) return 0;
    snprintf(slash + 1, sizeof program - (usize)(slash + 1 - program), "fake_%s", t->forge->header);
    snprintf(port_file, sizeof port_file, "%s/fake-%s.port", t->work, t->forge->header);
    snprintf(log, sizeof log, "%s/.git/fake-%s.log", project, t->forge->header);
    pid_t pid = fork();
    if (pid < 0) return 0;
    if (pid == 0) {
        int null = open("/dev/null", O_RDWR);
        if (null >= 0) {
            dup2(null, 0);
            dup2(null, 1);
        }
        execl(program, program, "--stay", "--port-file", port_file, "--log", log, (char *)NULL);
        _exit(127);
    }
    for (int i = 0; i < 200; i++) {
        FILE *f = fopen(port_file, "r");
        int port = 0;
        char end = 0;
        if (f) {
            // Whole only with its newline: the file may be read while it is being written.
            if (fscanf(f, "%d%c", &port, &end) != 2 || end != '\n') port = 0;
            fclose(f);
        }
        if (port > 0) {
            snprintf(url, cap, "http://127.0.0.1:%d", port);
            return pid;
        }
        usleep(50000);
    }
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
    return 0;
}

// The scripted Docker of a test that has `docker NAME`, listening on a socket in a folder of its
// own; `host` gets "unix://PATH". 0 when it could not be started.
static pid_t start_docker(AppTest *t, char *host, usize cap) {
    char program[1200], scenario[1400], sock[128];
    snprintf(program, sizeof program, "%s", g_wye);
    char *slash = strrchr(program, '/');
    if (!slash) return 0;
    snprintf(slash + 1, sizeof program - (usize)(slash + 1 - program), "fake_docker");
    snprintf(scenario, sizeof scenario, "%s/../data/docker/%s.json", g_tests_dir, t->docker);
    snprintf(t->docker_dir, sizeof t->docker_dir, "/tmp/wye-app-docker-XXXXXX");
    if (!mkdtemp(t->docker_dir)) return 0;
    snprintf(sock, sizeof sock, "%s/d.sock", t->docker_dir);
    pid_t pid = fork();
    if (pid < 0) return 0;
    if (pid == 0) {
        int null = open("/dev/null", O_RDWR);
        if (null >= 0) {
            dup2(null, 0);
            dup2(null, 1);
        }
        execl(program, program, "--socket", sock, "--scenario", scenario, (char *)NULL);
        _exit(127);
    }
    for (int i = 0; i < 200; i++) {
        if (os_file_info(sock).exists) {
            snprintf(host, cap, "unix://%s", sock);
            return pid;
        }
        usleep(50000);
    }
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
    rmdir(t->docker_dir);
    return 0;
}

// The `podman` of a test that has `podman NAME`: a link to the scripted Docker, in a folder of
// its own. False when it could not be made.
static bool make_podman(AppTest *t) {
    char program[1200], link[128];
    snprintf(program, sizeof program, "%s", g_wye);
    char *slash = strrchr(program, '/');
    if (!slash) return false;
    snprintf(slash + 1, sizeof program - (usize)(slash + 1 - program), "fake_docker");
    snprintf(t->podman_dir, sizeof t->podman_dir, "/tmp/wye-app-podman-XXXXXX");
    if (!mkdtemp(t->podman_dir)) {
        t->podman_dir[0] = 0;
        return false;
    }
    snprintf(link, sizeof link, "%s/podman", t->podman_dir);
    return symlink(program, link) == 0;
}

static void remove_podman(AppTest *t) {
    if (!t->podman_dir[0]) return;
    char link[128];
    snprintf(link, sizeof link, "%s/podman", t->podman_dir);
    unlink(link);
    rmdir(t->podman_dir);
    t->podman_dir[0] = 0;
}

static void stop_docker(AppTest *t) {
    if (!t->docker_pid) return;
    kill(t->docker_pid, SIGTERM);
    waitpid(t->docker_pid, NULL, 0);
    t->docker_pid = 0;
    rmdir(t->docker_dir); // the stand-in removed its socket
}

// "origin" is the repository the stand-in serves, and what git fetches from that address is
// the project itself: a pull request's commits are refs the test makes in it.
static bool make_forge_remote(const AppTest *t, const char *project) {
    char rewrite[1400];
    snprintf(rewrite, sizeof rewrite, "url.%s.insteadOf", project);
    const char *remote = t->forge->remote;
    return git_in(project, (const char *const[]){"remote", "add", "origin", remote, NULL}) &&
           git_in(project, (const char *const[]){"config", rewrite, remote, NULL});
}

// Where the service keeps the commits of pull request `number`: a ref of its own, or on
// Bitbucket the branch the fixture's `branches` file names. False when it names none.
static bool pull_ref(const AppTest *t, const char *dir, const char *number, char *ref, usize cap) {
    if (t->forge->pull_ref) {
        snprintf(ref, cap, t->forge->pull_ref, number);
        return true;
    }
    char path[1400], line[256], branch[200];
    snprintf(path, sizeof path, "%s/branches", dir);
    FILE *f = fopen(path, "r");
    bool found = false;
    while (f && !found && fgets(line, sizeof line, f)) {
        char n[32];
        found = sscanf(line, "%31s %199s", n, branch) == 2 && !strcmp(n, number);
    }
    if (f) fclose(f);
    if (found) snprintf(ref, cap, "refs/heads/%s", branch);
    return found;
}

// The pull requests a fixture comes with: each folder fixtures/NAME.pulls/N is the whole project
// as that pull request has it, committed on top of main where the service keeps the commits of
// a pull request (pull_ref).
static bool make_pulls(const AppTest *t, const char *project) {
    char dir[1300];
    snprintf(dir, sizeof dir, "%s/fixtures/%s.pulls", g_tests_dir, t->project);
    DIR *d = opendir(dir);
    if (!d) return true;
    bool ok = true;
    for (struct dirent *e; ok && (e = readdir(d));) {
        if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
        char tree[1600], ref[300];
        snprintf(tree, sizeof tree, "--work-tree=%s/%s", dir, e->d_name);
        ok =
            pull_ref(t, dir, e->d_name, ref, sizeof ref) &&
            git_in(project, (const char *const[]){"checkout", "--quiet", "-b", "wye-pull", NULL}) &&
            git_in(project, (const char *const[]){tree, "add", "-A", NULL}) &&
            git_in(project, (const char *const[]){"commit", "--quiet", "-m", ref, NULL}) &&
            git_in(project, (const char *const[]){"update-ref", ref, "HEAD", NULL}) &&
            git_in(project,
                   (const char *const[]){"checkout", "--quiet", "--force", "main", NULL}) &&
            git_in(project, (const char *const[]){"branch", "--quiet", "-D", "wye-pull", NULL});
    }
    closedir(d);
    return ok;
}

static bool start(AppTest *t) {
    snprintf(t->work, sizeof t->work, "%s/%s", g_work_dir, t->name);
    for (char *p = t->work + strlen(g_work_dir) + 1; *p; p++)
        if (*p == '/') *p = '~'; // one folder per test, whatever its area
    remove_tree(t->work);
    char project[1200], config[1200], output[1200], trash[1200], data[1200], devices[1200];
    snprintf(project, sizeof project, "%s/project", t->work);
    snprintf(config, sizeof config, "%s/config", t->work);
    snprintf(output, sizeof output, "%s/output.txt", t->work);
    snprintf(trash, sizeof trash, "%s/trash", t->work);
    snprintf(data, sizeof data, "%s/data", t->work);
    snprintf(devices, sizeof devices, "%s/devices", t->work);
    if (!os_make_dir(t->work) || !os_make_dir(config) || !os_make_dir(trash)) {
        fprintf(stderr, "%s: cannot make %s\n", t->name, t->work);
        return false;
    }
    if (t->project[0]) {
        char fixture[1200];
        snprintf(fixture, sizeof fixture, "%s/fixtures/%s", g_tests_dir, t->project);
        if (!os_file_info(fixture).is_dir || !os_copy_path(fixture, project)) {
            fprintf(stderr, "%s: cannot copy the fixture %s\n", t->name, fixture);
            return false;
        }
    } else if (!os_make_dir(project)) {
        return false;
    }
    if (t->git && !make_repository(project)) {
        fprintf(stderr, "%s: cannot make %s a git repository\n", t->name, project);
        return false;
    }
    if (t->repo[0][0]) {
        // Beside the project, as a folder added to it would be: "@PROJECT@/../FOLDER".
        char fixture[1200], beside[1200];
        snprintf(fixture, sizeof fixture, "%s/fixtures/%s", g_tests_dir, t->repo[1]);
        snprintf(beside, sizeof beside, "%s/%s", t->work, t->repo[0]);
        bool taken = false; // the runner's own folders
        for (const char *const *n =
                 (const char *const[]){"project", "config", "trash", "data", "devices", NULL};
             *n; n++)
            taken = taken || !strcmp(t->repo[0], *n);
        if (taken || !os_copy_path(fixture, beside) || !make_repository(beside) ||
            !git_in(beside, (const char *const[]){"checkout", "--quiet", "-b", t->repo[2], NULL})) {
            fprintf(stderr, "%s: cannot make the repository %s\n", t->name, beside);
            return false;
        }
    }
    if (t->history[0] && !make_history(project, t->history)) {
        fprintf(stderr, "%s: cannot make a history of %s\n", t->name, t->history);
        return false;
    }
    if (t->stash[0] && !make_stash(project, t->stash)) {
        fprintf(stderr, "%s: cannot stash a change to %s\n", t->name, t->stash);
        return false;
    }
    if (t->signed_out &&
        !git_in(project, (const char *const[]){"remote", "add", "origin", GITHUB_REMOTE, NULL})) {
        fprintf(stderr, "%s: cannot give the project a remote\n", t->name);
        return false;
    }
    char github[64] = "";
    t->forge_pid = 0;
    if (t->forge && (!make_pulls(t, project) || !make_forge_remote(t, project) ||
                     !(t->forge_pid = start_forge(t, project, github, sizeof github)))) {
        fprintf(stderr, "%s: the scripted hosting service cannot be started\n", t->name);
        return false;
    }
    char docker_host[160] = "";
    t->docker_pid = 0;
    if (t->docker[0] && !(t->docker_pid = start_docker(t, docker_host, sizeof docker_host))) {
        fprintf(stderr, "%s: the scripted Docker cannot be started\n", t->name);
        return false;
    }
    if (t->podman[0] && !make_podman(t)) {
        fprintf(stderr, "%s: the scripted podman cannot be made\n", t->name);
        remove_podman(t);
        return false;
    }
    fflush(stdout);
    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        if (t->podman[0]) {
            char path[4096], scenario[1400];
            const char *old = getenv("PATH");
            snprintf(path, sizeof path, "%s:%s", t->podman_dir, old ? old : "/usr/bin:/bin");
            setenv("PATH", path, 1);
            snprintf(scenario, sizeof scenario, "%s/../data/docker/%s.json", g_tests_dir,
                     t->podman);
            setenv("FAKE_PODMAN_SCENARIO", scenario, 1);
            unsetenv("FAKE_PODMAN_MACHINE");
            unsetenv("CONTAINER_HOST");
            unsetenv("XDG_RUNTIME_DIR");
        }
        if (t->forge) {
            setenv("WYE_TEST_GITHUB", github, 1);
            setenv(t->forge->token, "test-token", 1); // a placeholder: the stand-in takes any
            unsetenv("GITHUB_TOKEN");
        }
        if (t->docker[0]) setenv("DOCKER_HOST", docker_host, 1);
        if (t->kube[0]) {
            char scenario[1400];
            snprintf(scenario, sizeof scenario, "%s/../data/kube/%s.json", g_tests_dir, t->kube);
            setenv("FAKE_KUBE_SCENARIO", scenario, 1);
        }
        if (t->browser[0]) {
            char scenario[1400];
            snprintf(scenario, sizeof scenario, "%s/../data/browser/%s.json", g_tests_dir,
                     t->browser);
            setenv("WYE_FAKE_BROWSER_SCENARIO", scenario, 1);
        }
        int fd = open(output, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            dup2(fd, 1);
            dup2(fd, 2);
            close(fd);
        }
        setenv("WYE_CONFIG_DIR", config, 1);
        setenv("WYE_TRASH_DIR", trash, 1);
        setenv("WYE_DATA_DIR", data, 1);
        // No board of the person's is seen, and none is written to: the folder does not exist.
        setenv("WYE_DEVICES_DIR", devices, 1);
        setenv("WYE_IGNORE_INSTALLED_SERVERS", "1", 1);
        if (t->lsp)
            execl(g_wye, g_wye, "--test", t->file, project, (char *)NULL);
        else
            execl(g_wye, g_wye, "--test", t->file, "--no-lsp", project, (char *)NULL);
        _exit(127);
    }
    t->pid = pid;
    t->started_ns = os_now_ns();
    return true;
}

// The scripted model, started once for the tests that have `model`: its address goes into
// WYE_TEST_MODEL, which every test inherits. 0 when it could not be started.
static pid_t start_model(void) {
    char program[1200], port_file[1200];
    snprintf(program, sizeof program, "%s", g_wye);
    char *slash = strrchr(program, '/');
    if (!slash) return 0;
    snprintf(slash + 1, sizeof program - (usize)(slash + 1 - program), "fake_model");
    snprintf(port_file, sizeof port_file, "%s/fake-model.port", g_work_dir);
    unlink(port_file);
    pid_t pid = fork();
    if (pid < 0) return 0;
    if (pid == 0) {
        int null = open("/dev/null", O_RDWR);
        if (null >= 0) {
            dup2(null, 0);
            dup2(null, 1);
        }
        execl(program, program, "--stay", "--port-file", port_file, (char *)NULL);
        _exit(127);
    }
    for (int i = 0; i < 200; i++) {
        FILE *f = fopen(port_file, "r");
        int port = 0;
        char end = 0;
        if (f) {
            // Whole only with its newline: the file may be read while it is being written.
            if (fscanf(f, "%d%c", &port, &end) != 2 || end != '\n') port = 0;
            fclose(f);
        }
        if (port > 0) {
            char url[64];
            snprintf(url, sizeof url, "http://127.0.0.1:%d", port);
            setenv("WYE_TEST_MODEL", url, 1);
            return pid;
        }
        usleep(50000);
    }
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
    return 0;
}

static void report(AppTest *t) {
    f64 seconds = (f64)(os_now_ns() - t->started_ns) / 1e9;
    if (t->passed) {
        printf("ok    %s (%.1f s)\n", t->name, seconds);
        remove_tree(t->work);
        return;
    }
    if (t->timed_out)
        printf("FAIL  %s: timed out after %.0f s\n", t->name, seconds);
    else if (t->status == 2 && t->exits != 2)
        printf("FAIL  %s: the test is malformed (exit status 2)\n", t->name);
    else if (t->status >= 0)
        printf("FAIL  %s (exit status %d, expected %d)\n", t->name, t->status, t->exits);
    else
        printf("FAIL  %s: killed by signal %d\n", t->name, -t->status);
    char output[1200];
    snprintf(output, sizeof output, "%s/output.txt", t->work);
    FILE *f = fopen(output, "r");
    char line[4096];
    while (f && fgets(line, sizeof line, f)) printf("  | %s", line);
    if (f) fclose(f);
    print_rerun(t);
}

static bool selected(const AppTest *t, char **filters, int nfilters, char **tags, int ntags,
                     bool all) {
    if (nfilters) {
        bool any = false;
        for (int i = 0; i < nfilters && !any; i++) any = strstr(t->name, filters[i]) != NULL;
        if (!any) return false;
    }
    for (int i = 0; i < ntags; i++)
        if (!has_tag(t, tags[i])) return false;
    if (!all && has_tag(t, "slow")) {
        bool asked = false;
        for (int i = 0; i < ntags; i++) asked |= !strcmp(tags[i], "slow");
        if (!asked) return false;
    }
    // A test that takes a picture of the documentation writes outside its own folder.
    if (has_tag(t, "screenshot")) {
        bool asked = false;
        for (int i = 0; i < ntags; i++) asked |= !strcmp(tags[i], "screenshot");
        if (!asked) return false;
    }
    return true;
}

// Why a test cannot run on this machine, or NULL.
static const char *skip_reason(const AppTest *t) {
#ifndef __APPLE__
    if (has_tag(t, "macos")) return "macOS only";
#endif
    if (has_tag(t, "needs-emoji-font") &&
        !os_file_info("/System/Library/Fonts/Apple Color Emoji.ttc").exists &&
        !os_file_info("/usr/share/fonts/truetype/noto/NotoColorEmoji.ttf").exists)
        return "no colour emoji font";
    return NULL;
}

int main(int argc, char **argv) {
    u32 jobs = MIN(os_cpu_count(), 8);
    f64 timeout = 60;
    bool all = false;
    char *filters[64], *tags[16];
    int nfilters = 0, ntags = 0;
    for (int i = 1; i < argc; i++) {
        bool v = i + 1 < argc;
        if (!strcmp(argv[i], "--wye") && v)
            g_wye = argv[++i];
        else if (!strcmp(argv[i], "--tests") && v)
            g_tests_dir = argv[++i];
        else if (!strcmp(argv[i], "--work") && v)
            g_work_dir = argv[++i];
        else if (!strcmp(argv[i], "--jobs") && v) {
            int n = atoi(argv[++i]); // not inside MAX, which would read the next argument too
            jobs = (u32)MAX(n, 1);
        } else if (!strcmp(argv[i], "--timeout") && v)
            timeout = atof(argv[++i]);
        else if (!strcmp(argv[i], "--tag") && v && ntags < 16)
            tags[ntags++] = argv[++i];
        else if (!strcmp(argv[i], "--all"))
            all = true;
        else if (argv[i][0] == '-') {
            fprintf(stderr, "usage: wye_app_test --wye PATH --tests DIR --work DIR [--jobs N] "
                            "[--timeout S] [--tag TAG]... [--all] [FILTER...]\n");
            return 2;
        } else if (nfilters < 64)
            filters[nfilters++] = argv[i];
    }
    if (!g_wye || !g_tests_dir || !g_work_dir) {
        fprintf(stderr, "wye_app_test: --wye, --tests and --work are needed\n");
        return 2;
    }
    // Absolute paths: the tests run with the project as their folder of reference.
    static char wye_abs[1024], tests_abs[1024], work_abs[1024];
    os_make_dir(g_work_dir);
    if (!realpath(g_wye, wye_abs) || !realpath(g_tests_dir, tests_abs) ||
        !realpath(g_work_dir, work_abs)) {
        fprintf(stderr, "wye_app_test: %s\n", strerror(errno));
        return 2;
    }
    g_wye = wye_abs, g_tests_dir = tests_abs, g_work_dir = work_abs;
    // The stand-ins (fake_acp...) are built beside the editor: "@BIN@" in a test's settings.
    static char bin[1024];
    snprintf(bin, sizeof bin, "%s", wye_abs);
    if (strrchr(bin, '/')) *strrchr(bin, '/') = 0;
    setenv("WYE_TEST_BIN", bin, 1);

    find_tests(g_tests_dir, "");
    qsort(g_tests, g_count, sizeof g_tests[0], by_name);
    AppTest *run[MAX_TESTS];
    u32 nrun = 0, skipped = 0;
    for (u32 i = 0; i < g_count; i++) {
        AppTest *t = &g_tests[i];
        if (!selected(t, filters, nfilters, tags, ntags, all)) continue;
        const char *why = skip_reason(t);
        if (why) {
            printf("skip  %s: %s\n", t->name, why);
            skipped++;
            continue;
        }
        run[nrun++] = t;
    }
    if (!nrun) {
        printf("no test selected\n");
        return skipped ? 0 : 1;
    }
    pid_t model = 0;
    for (u32 i = 0; i < nrun && !model; i++)
        if (run[i]->model && !(model = start_model()))
            fprintf(stderr, "wye_app_test: the scripted model cannot be started; tests that "
                            "need it will fail\n");
    u64 began = os_now_ns();
    u32 next = 0, running = 0, failed = 0, quarantined = 0;
    while (next < nrun || running) {
        while (running < jobs && next < nrun) {
            AppTest *t = run[next++];
            if (start(t)) {
                running++;
            } else {
                t->done = true;
                t->status = 2;
                report(t);
                failed++;
            }
        }
        bool reaped = false;
        for (u32 i = 0; i < next; i++) {
            AppTest *t = run[i];
            if (t->done || !t->pid) continue;
            int st;
            pid_t r = waitpid(t->pid, &st, WNOHANG);
            if (r == 0 && (f64)(os_now_ns() - t->started_ns) / 1e9 > timeout) {
                kill(t->pid, SIGKILL);
                waitpid(t->pid, &st, 0);
                t->timed_out = true;
                r = t->pid;
            }
            if (r != t->pid) continue;
            if (t->forge_pid) {
                kill(t->forge_pid, SIGTERM);
                waitpid(t->forge_pid, NULL, 0);
                t->forge_pid = 0;
            }
            stop_docker(t);
            remove_podman(t);
            t->done = true;
            reaped = true;
            running--;
            t->status = WIFEXITED(st) ? WEXITSTATUS(st) : -WTERMSIG(st);
            t->passed = !t->timed_out && WIFEXITED(st) && WEXITSTATUS(st) == t->exits;
            report(t);
            if (!t->passed && has_tag(t, "quarantine"))
                quarantined++;
            else if (!t->passed)
                failed++;
        }
        if (!reaped) os_sleep_ms(10);
    }
    printf("%u passed, %u failed", nrun - failed - quarantined, failed);
    if (quarantined) printf(", %u failed in quarantine", quarantined);
    if (skipped) printf(", %u skipped", skipped);
    printf(" (%.1f s)\n", (f64)(os_now_ns() - began) / 1e9);
    if (model) {
        kill(model, SIGTERM);
        waitpid(model, NULL, 0);
    }
    return failed ? 1 : 0;
}
