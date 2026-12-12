// battop — 맥 배터리 실시간 TUI
// 빌드: make   실행: ./battop [초 간격, 기본 2]   한 번만 출력: ./battop --once
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define RST "\033[0m"
#define BOLD "\033[1m"
#define DIM "\033[2m"
#define GREEN "\033[38;2;80;220;140m"
#define YELLOW "\033[38;2;240;200;80m"
#define RED "\033[38;2;240;90;90m"
#define CYAN "\033[38;2;110;200;240m"
#define GREY "\033[38;2;130;130;145m"
#define BORDER "\033[38;2;90;90;110m"

#define MIN_W 36
#define MAX_W 64
#define LINE_CAP 1024
#define HIST_CAP 128

typedef struct {
    long pct, amperage, voltage, remaining, temperature, raw_max, design, cycles, updated;
    bool charging, external;
} Battery;

typedef struct {
    char lines[16][LINE_CAP];
    int n;
} Frame;

static volatile sig_atomic_t stop = 0;
static void on_signal(int sig) { (void)sig; stop = 1; }

#define ENTER_SCREEN "\033[?1049h\033[?25l"  // 대체 화면, 커서 숨김
#define LEAVE_SCREEN "\033[?25h\033[?1049l"

static void on_tstp(int sig) {  // Ctrl+Z: 화면을 되돌린 뒤 멈추고, fg 로 돌아오면 다시 들어간다
    write(STDOUT_FILENO, LEAVE_SCREEN, sizeof LEAVE_SCREEN - 1);
    signal(sig, SIG_DFL);
    raise(sig);
    write(STDOUT_FILENO, ENTER_SCREEN, sizeof ENTER_SCREEN - 1);
    signal(sig, on_tstp);
}

static long num(CFDictionaryRef d, const char *key) {
    CFStringRef k = CFStringCreateWithCString(NULL, key, kCFStringEncodingUTF8);
    CFNumberRef v = CFDictionaryGetValue(d, k);
    CFRelease(k);
    int64_t out = 0;  // SInt64 로 읽으면 부호 없는 64비트로 오는 음수 전류가 그대로 음수가 된다
    if (v && CFGetTypeID(v) == CFNumberGetTypeID()) CFNumberGetValue(v, kCFNumberSInt64Type, &out);
    return (long)out;
}

static bool flag(CFDictionaryRef d, const char *key) {
    CFStringRef k = CFStringCreateWithCString(NULL, key, kCFStringEncodingUTF8);
    CFBooleanRef v = CFDictionaryGetValue(d, k);
    CFRelease(k);
    return v && CFGetTypeID(v) == CFBooleanGetTypeID() && CFBooleanGetValue(v);
}

static bool read_battery(Battery *b) {
    io_service_t svc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("AppleSmartBattery"));
    if (!svc) return false;
    CFMutableDictionaryRef d = NULL;
    kern_return_t kr = IORegistryEntryCreateCFProperties(svc, &d, kCFAllocatorDefault, 0);
    IOObjectRelease(svc);
    if (kr != KERN_SUCCESS || !d) return false;
    *b = (Battery){
        .pct = num(d, "CurrentCapacity"),
        .amperage = num(d, "InstantAmperage"),
        .voltage = num(d, "Voltage"),
        .remaining = num(d, "TimeRemaining"),
        .temperature = num(d, "Temperature"),
        .raw_max = num(d, "AppleRawMaxCapacity"),
        .design = num(d, "DesignCapacity"),
        .cycles = num(d, "CycleCount"),
        .updated = num(d, "UpdateTime"),
        .charging = flag(d, "IsCharging"),
        .external = flag(d, "ExternalConnected"),
    };
    long max = num(d, "MaxCapacity");
    if (max > 0 && max != 100) b->pct = b->pct * 100 / max;  // Intel 맥은 mAh 로 준다
    if (b->raw_max <= 0) b->raw_max = max;
    CFRelease(d);
    return b->design > 0;
}

// 화면에 보이는 칸 수: ANSI 이스케이프는 0칸, 한글·전각·⚡ 은 2칸
static int vlen(const char *s) {
    int w = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        if (*p == 0x1b) {
            while (*p && !((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z'))) p++;
            if (*p) p++;
            continue;
        }
        unsigned cp;
        int len;
        if (*p < 0x80) cp = *p, len = 1;
        else if ((*p & 0xe0) == 0xc0) cp = *p & 0x1f, len = 2;
        else if ((*p & 0xf0) == 0xe0) cp = *p & 0x0f, len = 3;
        else cp = *p & 0x07, len = 4;
        int i = 1;
        for (; i < len && p[i]; i++) cp = (cp << 6) | (p[i] & 0x3f);
        p += i;  // 잘린 UTF-8 이면 NUL 을 넘어가지 않는다
        bool wide = (cp >= 0x1100 && cp <= 0x115f) || cp == 0x26a1 || (cp >= 0x2e80 && cp <= 0xa4cf) ||
                    (cp >= 0xac00 && cp <= 0xd7a3) || (cp >= 0xf900 && cp <= 0xfaff) ||
                    (cp >= 0xff00 && cp <= 0xff60) || (cp >= 0x1f300 && cp <= 0x1faff);
        w += wide ? 2 : 1;
    }
    return w;
}

static void cat(char *dst, const char *fmt, ...) {
    size_t used = strlen(dst);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(dst + used, LINE_CAP - used, fmt, ap);
    va_end(ap);
}

static void repeat(char *dst, const char *glyph, int n) {
    for (int i = 0; i < n; i++) cat(dst, "%s", glyph);
}

static const char *grade(double x, double good, double warn) {
    return x >= good ? GREEN : x >= warn ? YELLOW : RED;
}

static void gauge(char *dst, double frac, int width, const char *color) {
    static const char *parts[] = {"", "▏", "▎", "▍", "▌", "▋", "▊", "▉"};
    frac = frac < 0 ? 0 : frac > 1 ? 1 : frac;
    double full = frac * width;
    int n = (int)full;
    int part = n < width ? (int)((full - n) * 8) : 0;
    cat(dst, "%s", color);
    repeat(dst, "█", n);
    cat(dst, "%s%s", parts[part], GREY);
    repeat(dst, "░", width - n - (part ? 1 : 0));
    cat(dst, RST);
}

static void box(Frame *f, const char *title, char body[][LINE_CAP], int rows, int width) {
    char *top = f->lines[f->n++];
    snprintf(top, LINE_CAP, BORDER "╭─ " RST BOLD "%s" RST " " BORDER, title);
    repeat(top, "─", width - vlen(title) - 5);
    cat(top, "╮" RST);
    for (int i = 0; i < rows; i++) {
        char *l = f->lines[f->n++];
        snprintf(l, LINE_CAP, BORDER "│" RST " %s", body[i]);
        int pad = width - vlen(body[i]) - 3;
        repeat(l, " ", pad > 0 ? pad : 0);
        cat(l, BORDER "│" RST);
    }
    char *bottom = f->lines[f->n++];
    snprintf(bottom, LINE_CAP, BORDER "╰");
    repeat(bottom, "─", width - 2);
    cat(bottom, "╯" RST);
}

static void render(Frame *f, const Battery *b, const double *hist, const long *htime, int hn, int width) {
    static const char *spark[] = {"▁", "▂", "▃", "▄", "▅", "▆", "▇", "█"};
    int inner = width - 4;
    double watts = hist[hn - 1];
    f->n = 0;

    const char *state, *icon;
    if (b->charging) state = GREEN "충전 중" RST, icon = YELLOW "⚡" RST;
    else if (b->external) state = CYAN "전원 연결 · 충전 안 함" RST, icon = CYAN "⏻" RST;
    else state = GREY "배터리 사용" RST, icon = GREY "▮" RST;

    char remain[64];
    if (b->remaining > 0 && b->remaining < 65535)
        snprintf(remain, sizeof remain, "%ld시간 %02ld분", b->remaining / 60, b->remaining % 60);
    else
        snprintf(remain, sizeof remain, DIM "계산 중" RST);

    double temp = b->temperature / 100.0;
    double health = (double)b->raw_max / b->design;
    const char *lcol = grade(b->pct, 50, 20);
    const char *hcol = grade(health, 0.8, 0.6);
    const char *tcol = temp < 35 ? GREEN : temp < 42 ? YELLOW : RED;
    const char *pcol = watts > 0 ? GREEN : watts > -10 ? YELLOW : RED;

    double lo = hist[0], hi = hist[0], peak = 5;  // 그래프는 0 W 바닥, 최소 5 W 높이 — 작은 흔들림이 절벽처럼 보이지 않게
    for (int i = 0; i < hn; i++) {
        if (hist[i] < lo) lo = hist[i];
        if (hist[i] > hi) hi = hist[i];
        if (fabs(hist[i]) > peak) peak = fabs(hist[i]);
    }

    char body[3][LINE_CAP] = {{0}};
    snprintf(body[0], LINE_CAP, "%s " BOLD "%s%ld%%" RST "   %s", icon, lcol, b->pct, state);
    gauge(body[1], b->pct / 100.0, inner, lcol);
    snprintf(body[2], LINE_CAP, GREY "%s" RST "  " BOLD "%s" RST, b->charging ? "완충까지" : "남은 시간", remain);
    box(f, "배터리", body, 3, width);

    memset(body, 0, sizeof body);
    snprintf(body[0], LINE_CAP, BOLD "%s%+.1f W" RST "   " GREY "%+ld mA · %.2f V" RST, pcol, watts, b->amperage,
             b->voltage / 1000.0);
    cat(body[1], "%s", pcol);
    for (int i = 0; i < hn; i++) cat(body[1], "%s", spark[(int)(fabs(hist[i]) / peak * 7 + 0.5)]);
    cat(body[1], RST);
    if (hn > 1)
        snprintf(body[2], LINE_CAP, DIM "최근 %ld분 · %d회 측정 · %+.1f ~ %+.1f W" RST,
                 (htime[hn - 1] - htime[0] + 30) / 60, hn, lo, hi);
    else
        snprintf(body[2], LINE_CAP, DIM "macOS가 약 1분마다 값을 갱신해 점이 쌓인다" RST);
    box(f, "전력", body, 3, width);

    memset(body, 0, sizeof body);
    snprintf(body[0], LINE_CAP, GREY "건강도" RST "  " BOLD "%s%.1f%%" RST "   " GREY "%ld/%ld mAh" RST, hcol,
             health * 100, b->raw_max, b->design);
    gauge(body[1], health, inner, hcol);
    snprintf(body[2], LINE_CAP, GREY "온도" RST "    %s%.1f °C" RST "     " GREY "사이클" RST "  %ld회", tcol, temp,
             b->cycles);
    box(f, "셀 상태", body, 3, width);

    char clock[16];
    time_t now = time(NULL);
    strftime(clock, sizeof clock, "%H:%M:%S", localtime(&now));
    snprintf(f->lines[f->n++], LINE_CAP, DIM "  %s · 배터리 값 %ld초 전 · Ctrl+C 종료" RST, clock,
             (long)now - b->updated);
}

static int term_width(void) {
    struct winsize ws;
    int cols = ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col ? ws.ws_col : 80;
    int w = cols - 1;
    return w < MIN_W ? MIN_W : w > MAX_W ? MAX_W : w;
}

int main(int argc, char **argv) {
    bool once = argc > 1 && strcmp(argv[1], "--once") == 0;
    double interval = (!once && argc > 1) ? atof(argv[1]) : 2.0;
    if (!(interval > 0)) {  // nan 도 막는다
        fprintf(stderr, "사용법: battop [초 간격 > 0] | battop --once\n");
        return 2;
    }

    double hist[HIST_CAP];
    long htime[HIST_CAP];  // 각 점의 UpdateTime — 배터리 값이 실제로 바뀐 때만 점을 더한다
    int hn = 0;
    Battery b;
    Frame frame;

    if (once) {
        if (!read_battery(&b)) return fprintf(stderr, "배터리를 찾지 못했습니다\n"), 1;
        hist[hn] = b.amperage * b.voltage / 1e6, htime[hn++] = b.updated;
        render(&frame, &b, hist, htime, hn, term_width());
        for (int i = 0; i < frame.n; i++) printf("%s\n", frame.lines[i]);
        return 0;
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGQUIT, on_signal);
    signal(SIGHUP, on_signal);
    signal(SIGTSTP, on_tstp);
    printf(ENTER_SCREEN);
    while (!stop) {
        if (!read_battery(&b)) {
            printf(LEAVE_SCREEN);
            fprintf(stderr, "배터리를 찾지 못했습니다\n");
            return 1;
        }
        int width = term_width();
        int cap = width - 4;  // 그래프 길이 = 카드 안쪽 폭
        bool fresh = hn == 0 || b.updated != htime[hn - 1];
        int keep = fresh ? cap - 1 : cap;  // 폭이 줄면 새 점을 기다리지 않고 바로 자른다
        if (hn > keep) {
            memmove(hist, hist + (hn - keep), sizeof(double) * keep);
            memmove(htime, htime + (hn - keep), sizeof(long) * keep);
            hn = keep;
        }
        if (fresh) hist[hn] = b.amperage * b.voltage / 1e6, htime[hn++] = b.updated;
        render(&frame, &b, hist, htime, hn, width);
        printf("\033[H\n");  // 지우지 않고 덮어써 깜빡임을 없앤다
        for (int i = 0; i < frame.n; i++) printf("%s\033[K\n", frame.lines[i]);
        printf("\033[J");
        fflush(stdout);
        for (double slept = 0; slept < interval && !stop; slept += 0.1) usleep(100000);
    }
    printf(LEAVE_SCREEN);
    return 0;
}
