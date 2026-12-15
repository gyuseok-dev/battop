# battop

맥 배터리 상태를 터미널에 띄워 두고 보는 작은 TUI. C 파일 하나, 외부 의존성 없음.

![battop 스크린샷](docs/screenshot.png)

- **배터리** — 잔량 게이지, 충전 상태(⚡ 충전 중 · ⏻ 전원 연결 · ▮ 배터리), 남은 시간 또는 완충까지 시간
- **전력** — 배터리로 들어가고 나가는 전력(W·mA·V)과 측정값 흐름 스파크라인
- **셀 상태** — 건강도(설계 용량 대비 실제 최대 용량), 온도, 충전 사이클

값마다 상태에 따라 초록·노랑·빨강으로 칠하고, 터미널 폭(36~64칸)에 맞춰 그린다.

## 설치

macOS 12 이상과 Xcode Command Line Tools(`xcode-select --install`)가 필요하다. Apple Silicon 맥에서 확인했고, Intel 맥은 확인하지 않았다.

```sh
git clone https://github.com/gyuseok-dev/battop.git
cd battop
make
sudo make install            # /usr/local/bin/battop
# 또는 make install PREFIX=~/.local
```

## 사용법

```sh
battop          # 2초마다 다시 읽기, Ctrl+C 로 종료
battop 10       # 10초마다
battop --once   # 한 번만 출력하고 종료 (스크립트·캡처용)
```

## 동작 방식

- IOKit 으로 `AppleSmartBattery` 서비스의 속성을 직접 읽는다. `ioreg` 를 실행하지 않고, 루트 권한도 필요 없다.
- 전력은 `InstantAmperage × Voltage` 다. 방전 중에는 음수 전류가 부호 없는 64비트 값으로 오므로 부호 있는 정수로 읽는다.
- 건강도는 `AppleRawMaxCapacity / DesignCapacity` 다. 시스템 설정의 "최대 용량"은 반올림된 값이라 조금 다를 수 있다.
- **배터리 값은 macOS가 약 1분에 한 번만 갱신한다.** 몇 초마다 다시 읽어도 같은 값이 나오므로, 그래프에는 값이 실제로 바뀐 때(`UpdateTime`)만 점을 더하고, 아래 줄에 마지막 갱신이 몇 초 전인지 보여 준다. 순간 전력을 초 단위로 보려면 [macmon](https://github.com/vladkens/macmon) 같은 도구가 맞다.
- 그래프 바닥은 0 W, 높이는 최소 5 W 다. 쉴 때의 작은 흔들림이 절벽처럼 보이지 않게 하려는 것이다.
- 남은 시간은 macOS가 순간 소비량으로 계산한 값이라, 쉬고 있을 때는 크게 부풀어 보인다.
- 매 프레임을 지우지 않고 화면 맨 위부터 덮어써 깜빡이지 않는다. 대체 화면(alternate screen)을 쓰지 않으므로 종료한 뒤에도 마지막 화면이 터미널에 남는다.
