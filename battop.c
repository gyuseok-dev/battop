// battop — 맥 배터리 실시간 TUI
// 빌드: make   실행: ./battop [초 간격, 기본 2]   한 번만 출력: ./battop --once
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <math.h>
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

#define BAR BORDER "│" RST " "  // 카드 왼쪽 테두리
#define EOL "\033[K\n"          // 줄 끝: 앞 프레임에서 남은 글자를 지운다

#define MIN_W 36
#define MAX_W 64
#define HIST_CAP 128

typedef struct {
    long pct, amperage, voltage, remaining, temperature, raw_max, design, cycles, updated;
    bool charging, external;
} Battery;

static long num(CFDictionaryRef d, CFStringRef key) {
    CFNumberRef v = CFDictionaryGetValue(d, key);
    int64_t out = 0;  // SInt64 로 읽으면 부호 없는 64비트로 오는 음수 전류가 그대로 음수가 된다
    if (v && CFGetTypeID(v) == CFNumberGetTypeID()) CFNumberGetValue(v, kCFNumberSInt64Type, &out);
    return (long)out;
}

static bool flag(CFDictionaryRef d, CFStringRef key) { return CFDictionaryGetValue(d, key) == kCFBooleanTrue; }

static bool read_battery(Battery *b) {
    io_service_t svc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("AppleSmartBattery"));
    if (!svc) return false;
    CFMutableDictionaryRef d = NULL;
    kern_return_t kr = IORegistryEntryCreateCFProperties(svc, &d, kCFAllocatorDefault, 0);
    IOObjectRelease(svc);
    if (kr != KERN_SUCCESS || !d) return false;
    *b = (Battery){
        .pct = num(d, CFSTR("CurrentCapacity")),
        .amperage = num(d, CFSTR("InstantAmperage")),
        .voltage = num(d, CFSTR("Voltage")),
        .remaining = num(d, CFSTR("TimeRemaining")),
        .temperature = num(d, CFSTR("Temperature")),
        .raw_max = num(d, CFSTR("AppleRawMaxCapacity")),
        .design = num(d, CFSTR("DesignCapacity")),
        .cycles = num(d, CFSTR("CycleCount")),
        .updated = num(d, CFSTR("UpdateTime")),
        .charging = flag(d, CFSTR("IsCharging")),
        .external = flag(d, CFSTR("ExternalConnected")),
    };
    long max = num(d, CFSTR("MaxCapacity"));
    if (max > 0 && max != 100) b->pct = b->pct * 100 / max;  // Intel 맥은 mAh 로 준다
    if (b->raw_max <= 0) b->raw_max = max;
    CFRelease(d);
    return b->design > 0;
}

static void repeat(const char *glyph, int n) {
    for (int i = 0; i < n; i++) fputs(glyph, stdout);
}

static const char *grade(double x, double good, double warn) {
    return x >= good ? GREEN : x >= warn ? YELLOW : RED;
}

static void gauge(double frac, int width, const char *color) {
    static const char *parts[] = {"", "▏", "▎", "▍", "▌", "▋", "▊", "▉"};
    frac = frac < 0 ? 0 : frac > 1 ? 1 : frac;
    double full = frac * width;
    int n = (int)full;
    int part = n < width ? (int)((full - n) * 8) : 0;
    printf(BAR "%s", color);
    repeat("█", n);
    printf("%s%s", parts[part], GREY);
    repeat("░", width - n - (part ? 1 : 0));
    printf(RST EOL);
}

static void top(const char *title) { printf(BORDER "╭─ " RST BOLD "%s" RST EOL, title); }

static void bottom(int width) {
    printf(BORDER "╰");
    repeat("─", width - 2);
    printf(RST EOL);
}

static void render(const Battery *b, const double *hist, int hn, int width) {
    static const char *spark[] = {"▁", "▂", "▃", "▄", "▅", "▆", "▇", "█"};
    int inner = width - 4;
    double watts = hist[hn - 1];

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

    top("배터리");
    printf(BAR "%s " BOLD "%s%ld%%" RST "   %s" EOL, icon, lcol, b->pct, state);
    gauge(b->pct / 100.0, inner, lcol);
    printf(BAR GREY "%s" RST "  " BOLD "%s" RST EOL, b->charging ? "완충까지" : "남은 시간", remain);
    bottom(width);

    top("전력");
    printf(BAR BOLD "%s%+.1f W" RST "   " GREY "%+ld mA · %.2f V" RST EOL, pcol, watts, b->amperage,
           b->voltage / 1000.0);
    printf(BAR "%s", pcol);
    for (int i = 0; i < hn; i++) fputs(spark[(int)(fabs(hist[i]) / peak * 7 + 0.5)], stdout);
    printf(RST EOL);
    if (hn > 1) printf(BAR DIM "%d회 측정 · %+.1f ~ %+.1f W" RST EOL, hn, lo, hi);
    else printf(BAR DIM "macOS가 약 1분마다 값을 갱신해 점이 쌓인다" RST EOL);
    bottom(width);

    top("셀 상태");
    printf(BAR GREY "건강도" RST "  " BOLD "%s%.1f%%" RST "   " GREY "%ld/%ld mAh" RST EOL, hcol, health * 100,
           b->raw_max, b->design);
    gauge(health, inner, hcol);
    printf(BAR GREY "온도" RST "    %s%.1f °C" RST "     " GREY "사이클" RST "  %ld회" EOL, tcol, temp, b->cycles);
    bottom(width);

    char clock[16];
    time_t now = time(NULL);
    strftime(clock, sizeof clock, "%H:%M:%S", localtime(&now));
    printf(DIM "  %s · 배터리 값 %ld초 전 · Ctrl+C 종료" RST EOL, clock, (long)now - b->updated);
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
    if (!(interval >= 0.1 && interval <= 3600)) {  // nan·inf 와 IOKit 을 쉼 없이 읽는 너무 짧은 간격을 막는다
        fprintf(stderr, "사용법: battop [초 간격 0.1~3600] | battop --once\n");
        return 2;
    }

    double hist[HIST_CAP];
    int hn = 0;
    long last = -1;  // 마지막 점의 UpdateTime — 배터리 값이 실제로 바뀐 때만 점을 더한다
    Battery b;
    for (;;) {
        if (!read_battery(&b)) return fprintf(stderr, "배터리를 찾지 못했습니다\n"), 1;
        int width = term_width();
        int cap = width - 4;  // 그래프 길이 = 카드 안쪽 폭
        bool fresh = b.updated != last;
        int keep = fresh ? cap - 1 : cap;  // 폭이 줄면 새 점을 기다리지 않고 바로 자른다
        if (hn > keep) {
            memmove(hist, hist + (hn - keep), sizeof(double) * keep);
            hn = keep;
        }
        if (fresh) hist[hn++] = b.amperage * b.voltage / 1e6, last = b.updated;

        if (!once) printf("\033[H\033[K\n");  // 지우지 않고 맨 위부터 덮어써 깜빡임을 없앤다
        render(&b, hist, hn, width);
        if (once) return 0;
        printf("\033[J");
        fflush(stdout);
        struct timespec ts = {(time_t)interval, (long)((interval - (time_t)interval) * 1e9)};
        nanosleep(&ts, NULL);
    }
}
