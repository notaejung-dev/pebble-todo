# To-Do (할 일) — Pebble Time 2 watchapp

Add to-do items by voice on your Pebble Time 2, kept in sync with Google Calendar.
Say "Visit room 503 tomorrow at 2 PM" and the item is added to the list and to your default Google Calendar.

> 한국어 설명은 [아래](#할-일--pebble-time-2-워치앱)에 있습니다.

## How it works
Watch microphone → phone (PebbleKit JS inside the Pebble app) → Tailscale → relay server on your home PC (the same server as the [AI app](https://github.com/notaejung-dev/pebble-ai), code in [`pebble-ai/pc-server`](https://github.com/notaejung-dev/pebble-ai/tree/main/pc-server)) → Soniox (speech-to-text) → Gemini 3.5 Flash (splits the title, date, time and place) → Google Calendar

## Requirements
- Pebble Time 2 (`emery` platform)
- The relay server from [pebble-ai](https://github.com/notaejung-dev/pebble-ai) running on a PC that stays on
- [Tailscale](https://tailscale.com/) on both the phone and the PC
- Your own Soniox and Gemini API keys, and a Google account for Calendar

## Features
- Mark an item done and its calendar event gets a ✅ in front of the title
- Items without a date stay only in the list. A date without a time becomes an all-day event; with a time, a 1-hour event.
- If the PC can't be reached, items are saved on the phone and sent again later. Words like "tomorrow" are based on when you spoke, not when the PC received it.

## Build
```
cp src/pkjs/config.example.js src/pkjs/config.js   # same values as the AI app
pebble build
pebble install --emulator emery
```
Also set the Internet permission domain in `package.json` to your PC's address.

## Buttons
- Select (short): start listening on "+ 말해서 추가" (add by voice), or toggle done on an item
- Select (long): item menu (delete; also deletes the calendar event)
- Up / Down: move · Back: back / cancel

## Status
A personal project built for my own setup (Korean speech by default). Issues and pull requests are welcome.

## License
MIT — see [LICENSE](LICENSE).

---

# 할 일 — Pebble Time 2 워치앱

Pebble Time 2(emery)에서 말로 할 일을 추가하고, 구글 캘린더와 함께 관리하는 앱.
"내일 오후 2시에 금오공대 산학관 503호 방문"이라고 말하면 목록에 추가되고 구글 캘린더(기본 캘린더)에도 등록된다.

## 구조
시계 마이크 → 폰(Pebble 앱 안 PebbleKit JS) → Tailscale → 집 PC 중계 서버("AI" 앱과 같은 서버, 코드는 [pebble-ai/pc-server](https://github.com/notaejung-dev/pebble-ai/tree/main/pc-server))
→ Soniox(음성 인식) → 제미나이 3.5 Flash(제목·날짜·시간·장소 나누기) → 구글 캘린더

## 버튼
- 목록에서 오른쪽 가운데 짧게: 맨 위 "+ 말해서 추가"면 듣기 시작, 항목이면 완료/완료 취소
- 오른쪽 가운데 길게: 항목 메뉴(삭제). 삭제하면 캘린더 일정도 지움
- 오른쪽 위·아래: 이동 / 왼쪽: 뒤로·취소
- 듣는 중: 1.5초 조용하면 자동으로 끝, 가운데로 바로 끝, 최대 30초

## 규칙
- 완료하면 캘린더 일정 제목 앞에 ✅ 붙임 (완료 취소하면 뗌)
- 날짜·시간 없이 말한 항목은 목록에만 (캘린더에 안 올림)
- 날짜만 있고 시간이 없으면 캘린더에 종일 일정으로 등록. 시간이 있으면 기본 1시간 일정
- 정렬: 안 한 일(날짜·시간 순 → 날짜 없는 것 → 등록 대기) → 완료한 일
- 날짜가 지난 항목도 지울 때까지 남겨 둠
- PC에 연결되지 않으면 폰에 저장했다가 앱이 열려 있을 때 20초→40초→…최대 2분 간격으로 다시 보냄.
  "내일" 같은 말은 PC가 늦게 받아도 **말한 시각** 기준으로 계산

## 폴더
- `src/c/main.c` — 시계 앱: 목록, 듣는 중, 등록 중, 등록됨(3초), 안내·오류, 삭제 메뉴
- `src/pkjs/index.js` — 폰: 마이크 소리 모으기·말 끝 감지, PC 호출, 대기열·재전송, 목록 저장·정렬
- `src/pkjs/config.example.js` — PC 주소·비밀번호 양식. `config.js`로 복사해서 채움(저장소에 안 올림)
- `resources/images/menu_icon.png` — 25x25 아이콘(검은 둥근 사각형 + 흰 체크)

## 빌드
```
cp src/pkjs/config.example.js src/pkjs/config.js   # 값 채우기 (AI 앱과 같은 값)
pebble build
pebble install --emulator emery
```
`package.json`의 Internet 권한 도메인도 PC 주소와 같게 맞춘다.

## PC 중계 서버 약속 (헤더 X-Token)
| 요청 | 보내는 값 | 받는 값 |
|---|---|---|
| POST /todo/add | `{id, said_at, audio_wav_b64}` 또는 `{id, said_at, text}` | `{item}` — 같은 id로 다시 오면 다시 등록하지 않고 저장된 항목 반환 |
| POST /todo/done | `{id, done}` | `{item}` — 캘린더 제목 ✅ 붙이기/떼기 |
| POST /todo/delete | `{id}` | `{ok: true}` — 없는 id여도 ok (캘린더 일정도 삭제) |
| GET /todo/list | — | `{items: [item…]}` |
| 오류 | | `{error: "시계에 보여 줄 짧은 이유"}` |

item = `{id, title, date: "YYYY-MM-DD"|null, time: "HH:MM"|null, location|null, done, in_calendar, created_at}`
