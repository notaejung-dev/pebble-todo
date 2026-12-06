// Pebble Time 2(emery)용 "할 일" 워치앱
// 흐름: 할 일 목록 → (+ 말해서 추가) 듣는 중 → 등록 중 → 등록됨(3초 뒤 목록으로)
// 목록에서: 가운데 짧게 = 완료/완료 취소, 가운데 길게 = 메뉴(삭제)
// 목록의 원본은 집 PC에 있고, 폰(PebbleKit JS)이 받아서 시계로 보내 준다.
#include <pebble.h>

// ---------- 상수 ----------
#define MAX_ITEMS     40     // 시계에 보여 주는 최대 항목 수 (폰이 미리 잘라서 보냄)
#define ID_LEN        24     // 항목 번호 글자 길이
#define TITLE_LEN     128    // 제목 버퍼(바이트). 한글 약 40자
#define WHEN_LEN      32     // "12/7(월) 14:00" 같은 날짜 표시 버퍼
#define TEXT_MAX      512    // 받아쓰기 결과 버퍼
#define MARGIN        6      // 글자 좌우 여백
#define BOX           14     // 체크 상자 크기
#define TEXT_X        (MARGIN + BOX + 8)   // 글자가 시작하는 x 위치
#define TITLE_MAX_H   44     // 제목은 최대 2줄까지
#define LISTEN_MAX_MS 35000  // 듣기 최대 시간(폰의 30초 제한 + 여유. 폰이 끄라고 못 알려 줄 때 대비)
#define RESULT_MS     3000   // "등록됨" 화면을 보여 주는 시간
#define LOAD_WAIT_MS  6000   // 이 시간 안에 폰에서 목록이 안 오면 "폰 연결 안 됨" 표시

// 폰(PebbleKit JS)과 약속한 명령·상태 값 (index.js와 같아야 함)
#define CMD_TEXT_ADD    1    // 시계 → 폰: 글자로 추가 (기본 받아쓰기로 만든 글자)
#define CMD_LISTEN_END  2    // 시계 → 폰: 녹음 끝, 이 녹음으로 추가해 달라
#define CMD_CANCEL      3    // 시계 → 폰: 듣기 취소(녹음 버림)
#define CMD_DONE        4    // 시계 → 폰: 완료/완료 취소 (ITEMID, DONE)
#define CMD_DELETE      5    // 시계 → 폰: 삭제 (ITEMID)
#define STATUS_ITEM     0    // 폰 → 시계: 목록 한 줄 (IDX, TOTAL, ITEMID, TITLE, WHEN, DONE, WAIT). TOTAL=0이면 빈 목록
#define STATUS_ADDED    1    // 폰 → 시계: 등록됨 (REQID, TITLE, WHEN, INCAL)
#define STATUS_NO_PC    2    // 폰 → 시계: PC 연결 안 됨 (폰에 저장, 연결되면 자동 등록)
#define STATUS_ERROR    3    // 폰 → 시계: 오류 (ERRMSG)
#define STATUS_STOP_MIC 4    // 폰 → 시계: 말이 끝났으니 마이크를 꺼라 (ERRMSG가 있으면 말소리 없음)
#define STATUS_INFO     5    // 폰 → 시계: 안내 (ERRMSG). 예: 등록이 늦어짐

// ---------- 할 일 항목 ----------
typedef struct {
  char id[ID_LEN];
  char title[TITLE_LEN];
  char when[WHEN_LEN];   // 날짜·시간 표시 글자. 없으면 빈 글자
  bool done;             // 완료했는지
  bool wait;             // PC에 아직 등록되지 않았는지(등록 대기)
} Item;

static Item s_items[MAX_ITEMS];   // 지금 화면에 보이는 목록
static int  s_count = 0;
static Item s_stage[MAX_ITEMS];   // 폰에서 받는 중인 새 목록(다 받으면 s_items로 옮김)
static int  s_stage_got = 0;      // 새 목록을 몇 줄 받았는지
static bool s_loaded = false;     // 폰에서 목록을 한 번이라도 받았는지
static bool s_load_failed = false;// 시간 안에 목록이 안 왔는지
static bool s_keep_row = false;   // 다음 목록이 오면 선택 위치를 줄 번호 그대로 둘지(완료·삭제 직후)

// ---------- 화면(창)과 레이어 ----------
static Window *s_list_window, *s_listen_window, *s_wait_window, *s_result_window, *s_msg_window;
static MenuLayer *s_menu;
static StatusBarLayer *s_status_bar;
static Layer *s_listen_layer, *s_wait_layer, *s_result_layer;
static TextLayer *s_msg_icon, *s_msg_text;

// ---------- 상태 ----------
static DictationSession *s_dictation;
static int  s_req_id = 0;              // 추가 요청 번호(늦게 온 옛 결과를 걸러 내는 용도)
static bool s_waiting = false;         // "등록 중" 결과를 기다리는 중인지
static bool s_listening = false;       // 시계 마이크 소리를 폰으로 보내는 중인지
static bool s_mic_started = false;     // 폰이 마이크 스트림을 받아들였는지
static AppTimer *s_listen_timer = NULL;
static AppTimer *s_result_timer = NULL;
static AppTimer *s_load_timer = NULL;
static char s_text[TEXT_MAX];          // 받아쓰기 결과
static char s_target_id[ID_LEN];       // 길게 눌러 메뉴를 연 항목 번호
static ActionMenuLevel *s_action_root = NULL;

// "등록됨" 화면에 보여 줄 내용
static char s_res_title[TITLE_LEN];
static char s_res_when[WHEN_LEN];
static bool s_res_incal = false;

// 안내·오류 화면 글자
static char s_msg_icon_buf[4];
static char s_msg_text_buf[160];

// ---------- 함수 미리 선언 ----------
static void start_listening(void);
static void show_message(const char *icon, const char *text);

// =====================================================================
// 공통 도우미
// =====================================================================

// 창이 화면 스택에 있으면 내린다(애니메이션 없이)
static void remove_if_shown(Window *w) {
  if (w && window_stack_contains_window(w)) {
    window_stack_remove(w, false);
  }
}

// 글자를 버퍼 크기에 맞춰 안전하게 복사 (항상 끝에 '\0')
static void copy_str(char *dst, size_t size, const char *src) {
  if (!src) src = "";
  strncpy(dst, src, size - 1);
  dst[size - 1] = '\0';
}

// 메시지에서 글자 값 꺼내기 (없으면 빈 글자)
static const char *tuple_str(DictionaryIterator *iter, uint32_t key) {
  Tuple *t = dict_find(iter, key);
  return (t && t->type == TUPLE_CSTRING) ? t->value->cstring : "";
}

// 메시지에서 숫자 값 꺼내기 (없으면 def)
static int tuple_int(DictionaryIterator *iter, uint32_t key, int def) {
  Tuple *t = dict_find(iter, key);
  return t ? (int)t->value->int32 : def;
}

// 항목 번호로 목록에서 위치 찾기 (없으면 -1)
static int find_item(const char *id) {
  for (int i = 0; i < s_count; i++) {
    if (strcmp(s_items[i].id, id) == 0) return i;
  }
  return -1;
}

// =====================================================================
// 1. 할 일 목록 화면 (MenuLayer)
//    0번 줄 = "+ 말해서 추가", 1번 줄부터 = 할 일 항목
// =====================================================================

static uint16_t list_rows(MenuLayer *ml, uint16_t section, void *ctx) {
  return 1 + s_count;
}

// 항목 제목의 높이(최대 2줄)
static int title_height(const Item *it, int width) {
  GSize s = graphics_text_layout_get_content_size(
      it->title, fonts_get_system_font(FONT_KEY_GOTHIC_18),
      GRect(0, 0, width, TITLE_MAX_H), GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft);
  int h = s.h + 4;
  if (h < 22) h = 22;
  if (h > TITLE_MAX_H) h = TITLE_MAX_H;
  return h;
}

// 한 줄 높이: 추가 줄은 고정, 항목 줄은 날짜 줄 + 제목 높이
static int16_t list_row_height(MenuLayer *ml, MenuIndex *idx, void *ctx) {
  if (idx->row == 0) return 44;
  const Item *it = &s_items[idx->row - 1];
  GRect b = layer_get_bounds(menu_layer_get_layer(ml));
  int width = b.size.w - TEXT_X - MARGIN;
  int h = 4 + (it->when[0] ? 16 : 0) + title_height(it, width) + 4;
  return h < 36 ? 36 : h;
}

// 체크 상자 그리기 (완료면 채우고 체크 표시)
static void draw_checkbox(GContext *ctx, int x, int y, bool done, bool highlighted) {
  GColor line = highlighted ? GColorWhite : GColorBlack;
  GColor fill_bg = highlighted ? GColorBlack : GColorWhite;
  graphics_context_set_stroke_color(ctx, line);
  graphics_context_set_stroke_width(ctx, 2);
  graphics_draw_rect(ctx, GRect(x, y, BOX, BOX));
  if (done) {
    graphics_context_set_fill_color(ctx, line);
    graphics_fill_rect(ctx, GRect(x, y, BOX, BOX), 0, GCornerNone);
    graphics_context_set_stroke_color(ctx, fill_bg);
    graphics_draw_line(ctx, GPoint(x + 3, y + 7), GPoint(x + 6, y + 10));
    graphics_draw_line(ctx, GPoint(x + 6, y + 10), GPoint(x + 11, y + 3));
  }
}

// 한 줄 그리기
static void list_draw_row(GContext *ctx, const Layer *cell, MenuIndex *idx, void *data) {
  bool hl = menu_cell_layer_is_highlighted(cell);

  // 0번 줄: 말해서 추가 (목록을 아직 못 받았으면 아래에 상태 표시)
  if (idx->row == 0) {
    const char *sub = NULL;
    if (!s_loaded) sub = s_load_failed ? "폰 연결 안 됨" : "목록 불러오는 중…";
    menu_cell_basic_draw(ctx, cell, "+ 말해서 추가", sub, NULL);
    return;
  }

  const Item *it = &s_items[idx->row - 1];
  GRect b = layer_get_bounds(cell);
  int width = b.size.w - TEXT_X - MARGIN;
  int y = 4;

  // 글자 색: 선택된 줄은 흰색, 완료·등록 대기 항목은 회색
  GColor main_color = hl ? GColorWhite : ((it->done || it->wait) ? GColorDarkGray : GColorBlack);
  GColor sub_color = hl ? GColorWhite : GColorDarkGray;

  // 체크 상자는 첫 글자 줄 높이에 맞춤
  draw_checkbox(ctx, MARGIN, y + 3, it->done, hl);

  // 날짜·시간 줄 (있을 때만)
  if (it->when[0]) {
    graphics_context_set_text_color(ctx, sub_color);
    graphics_draw_text(ctx, it->when, fonts_get_system_font(FONT_KEY_GOTHIC_14_BOLD),
                       GRect(TEXT_X, y - 2, width, 18), GTextOverflowModeTrailingEllipsis,
                       GTextAlignmentLeft, NULL);
    y += 16;
  }

  // 제목 (최대 2줄, 넘치면 …)
  graphics_context_set_text_color(ctx, main_color);
  graphics_draw_text(ctx, it->title, fonts_get_system_font(FONT_KEY_GOTHIC_18),
                     GRect(TEXT_X, y - 4, width, title_height(it, width)),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
}

// 폰에 항목 명령 보내기 (완료/삭제)
static bool send_item_cmd(int cmd, const char *id, int done) {
  DictionaryIterator *out;
  if (app_message_outbox_begin(&out) != APP_MSG_OK) return false;
  dict_write_int32(out, MESSAGE_KEY_CMD, cmd);
  dict_write_cstring(out, MESSAGE_KEY_ITEMID, id);
  if (cmd == CMD_DONE) dict_write_int32(out, MESSAGE_KEY_DONE, done);
  return app_message_outbox_send() == APP_MSG_OK;
}

// 가운데 짧게: 0번 줄이면 말해서 추가, 항목이면 완료/완료 취소
static void list_select(MenuLayer *ml, MenuIndex *idx, void *ctx) {
  if (idx->row == 0) {
    start_listening();
    return;
  }
  Item *it = &s_items[idx->row - 1];
  bool new_done = !it->done;
  if (!send_item_cmd(CMD_DONE, it->id, new_done ? 1 : 0)) {
    show_message("!", "폰 연결 안 됨");
    return;
  }
  it->done = new_done;          // 폰의 답을 기다리지 않고 바로 화면에 반영
  s_keep_row = true;            // 정렬된 목록이 다시 와도 커서는 같은 줄에 (다음 항목을 이어서 체크하기 쉽게)
  layer_mark_dirty(menu_layer_get_layer(ml));
}

// ---- 길게 눌렀을 때 뜨는 메뉴 (삭제) ----

// "삭제"를 골랐을 때
static void action_delete(ActionMenu *menu, const ActionMenuItem *action, void *ctx) {
  int i = find_item(s_target_id);
  if (i < 0) return;
  if (!send_item_cmd(CMD_DELETE, s_target_id, 0)) {
    show_message("!", "폰 연결 안 됨");
    return;
  }
  // 화면에서 바로 지움
  for (int k = i; k < s_count - 1; k++) s_items[k] = s_items[k + 1];
  s_count--;
  s_keep_row = true;
  menu_layer_reload_data(s_menu);
  MenuIndex sel = menu_layer_get_selected_index(s_menu);
  if ((int)sel.row > s_count) {
    menu_layer_set_selected_index(s_menu, MenuIndex(0, s_count), MenuRowAlignCenter, false);
  }
}

// 메뉴가 닫히면 메뉴 자료를 정리
static void action_closed(ActionMenu *menu, const ActionMenuItem *performed, void *ctx) {
  if (s_action_root) {
    action_menu_hierarchy_destroy(s_action_root, NULL, NULL);
    s_action_root = NULL;
  }
}

// 가운데 길게: 항목 메뉴 열기
static void list_long_select(MenuLayer *ml, MenuIndex *idx, void *ctx) {
  if (idx->row == 0 || s_action_root) return;
  copy_str(s_target_id, sizeof(s_target_id), s_items[idx->row - 1].id);
  s_action_root = action_menu_level_create(1);
  action_menu_level_add_action(s_action_root, "삭제", action_delete, NULL);
  ActionMenuConfig config = (ActionMenuConfig) {
    .root_level = s_action_root,
    .colors = { .background = GColorBlack, .foreground = GColorWhite },
    .align = ActionMenuAlignCenter,
    .did_close = action_closed,
  };
  action_menu_open(&config);
}

// 목록이 시간 안에 안 오면 "폰 연결 안 됨" 표시
static void load_timeout(void *ctx) {
  s_load_timer = NULL;
  if (!s_loaded) {
    s_load_failed = true;
    if (s_menu) layer_mark_dirty(menu_layer_get_layer(s_menu));
  }
}

static void list_window_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  GRect b = layer_get_bounds(root);

  // 위쪽 시계 표시줄(시간)
  s_status_bar = status_bar_layer_create();
  status_bar_layer_set_colors(s_status_bar, GColorBlack, GColorWhite);
  layer_add_child(root, status_bar_layer_get_layer(s_status_bar));

  s_menu = menu_layer_create(GRect(0, STATUS_BAR_LAYER_HEIGHT, b.size.w, b.size.h - STATUS_BAR_LAYER_HEIGHT));
  menu_layer_set_callbacks(s_menu, NULL, (MenuLayerCallbacks) {
    .get_num_rows = list_rows,
    .get_cell_height = list_row_height,
    .draw_row = list_draw_row,
    .select_click = list_select,
    .select_long_click = list_long_select,
  });
  menu_layer_set_highlight_colors(s_menu, GColorBlack, GColorWhite);
  menu_layer_set_click_config_onto_window(s_menu, window);   // 위·아래 이동, 가운데 선택, 왼쪽은 앱 종료
  layer_add_child(root, menu_layer_get_layer(s_menu));
}

static void list_window_unload(Window *window) {
  menu_layer_destroy(s_menu);
  s_menu = NULL;
  status_bar_layer_destroy(s_status_bar);
}

// 새 목록을 다 받았을 때: 화면 목록을 바꾸고 선택 위치를 맞춘다
static void apply_new_list(int total) {
  int old_row = 0;
  char old_id[ID_LEN] = "";
  if (s_menu) {
    old_row = menu_layer_get_selected_index(s_menu).row;
    if (old_row >= 1 && old_row - 1 < s_count) copy_str(old_id, sizeof(old_id), s_items[old_row - 1].id);
  }

  memcpy(s_items, s_stage, sizeof(Item) * total);
  s_count = total;
  s_loaded = true;
  s_load_failed = false;

  // 보통은 같은 항목을 계속 선택. 완료·삭제 직후에는 줄 번호를 그대로 둠
  int row = old_row;
  if (!s_keep_row && old_id[0]) {
    int i = find_item(old_id);
    if (i >= 0) row = i + 1;
  }
  s_keep_row = false;
  if (row > s_count) row = s_count;
  if (row < 0) row = 0;

  if (s_menu) {
    menu_layer_reload_data(s_menu);
    menu_layer_set_selected_index(s_menu, MenuIndex(0, row), MenuRowAlignCenter, false);
  }
}

// =====================================================================
// 2. 듣기: 시계 마이크 → 폰 → PC(Soniox)
//    마이크를 쓸 수 없으면(권한 거부·펌웨어 미지원) Pebble 기본 받아쓰기로 넘어간다
// =====================================================================

// "등록 중" 화면 띄우기 (결과가 오면 등록됨/안내 화면으로 바뀜)
static void show_waiting(void) {
  s_waiting = true;
  remove_if_shown(s_listen_window);
  remove_if_shown(s_result_window);
  remove_if_shown(s_wait_window);
  window_stack_push(s_wait_window, true);
}

// 기본 받아쓰기가 끝났을 때: 글자를 폰으로 보냄
static void dictation_done(DictationSession *session, DictationSessionStatus status,
                           char *transcription, void *ctx) {
  if (status != DictationSessionStatusSuccess || !transcription || !transcription[0]) {
    return;  // 취소·인식 실패 시에는 목록 그대로
  }
  copy_str(s_text, sizeof(s_text), transcription);
  DictionaryIterator *out;
  if (app_message_outbox_begin(&out) != APP_MSG_OK) { show_message("!", "폰 연결 안 됨"); return; }
  s_req_id++;
  dict_write_int32(out, MESSAGE_KEY_CMD, CMD_TEXT_ADD);
  dict_write_int32(out, MESSAGE_KEY_REQID, s_req_id);
  dict_write_cstring(out, MESSAGE_KEY_TEXT, s_text);
  if (app_message_outbox_send() != APP_MSG_OK) { show_message("!", "폰 연결 안 됨"); return; }
  show_waiting();
}

static void start_dictation(void) {
  if (!s_dictation) {
    show_message("!", "이 시계에서는 음성 입력을 쓸 수 없습니다");
    return;
  }
  dictation_session_start(s_dictation);
}

// "듣는 중" 화면 그리기
static void listen_draw(Layer *layer, GContext *ctx) {
  GRect b = layer_get_unobstructed_bounds(layer);
  int cx = b.size.w / 2;
  int top = b.origin.y + b.size.h / 2 - 70;
  graphics_context_set_stroke_color(ctx, GColorBlack);
  graphics_context_set_stroke_width(ctx, 3);
  graphics_draw_circle(ctx, GPoint(cx, top + 22), 18);
  if (s_mic_started) {   // 폰이 소리를 받기 시작하면 원 안을 채움
    graphics_context_set_fill_color(ctx, GColorOrange);
    graphics_fill_circle(ctx, GPoint(cx, top + 22), 9);
  }
  graphics_context_set_text_color(ctx, GColorBlack);
  graphics_draw_text(ctx, "듣는 중…", fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD),
                     GRect(0, top + 46, b.size.w, 30), GTextOverflowModeTrailingEllipsis,
                     GTextAlignmentCenter, NULL);
  graphics_context_set_text_color(ctx, GColorDarkGray);
  graphics_draw_text(ctx, "할 일 추가", fonts_get_system_font(FONT_KEY_GOTHIC_18),
                     GRect(0, top + 76, b.size.w, 24), GTextOverflowModeTrailingEllipsis,
                     GTextAlignmentCenter, NULL);
  graphics_draw_text(ctx, "가운데: 끝  ·  왼쪽: 취소", fonts_get_system_font(FONT_KEY_GOTHIC_14),
                     GRect(0, top + 104, b.size.w, 20), GTextOverflowModeTrailingEllipsis,
                     GTextAlignmentCenter, NULL);
}

// 마이크 끄기 (켜져 있을 때만)
static void mic_off(void) {
  if (s_listen_timer) { app_timer_cancel(s_listen_timer); s_listen_timer = NULL; }
#if defined(PBL_MICROPHONE) && !defined(PBL_SDK_FROZEN)
  if (mic_stream_to_phone_is_active()) mic_stream_to_phone_stop();
#endif
}

// 말 끝: 마이크를 끄고 폰에 "이 녹음으로 추가해" 보낸 뒤 "등록 중" 화면으로
static void finish_listening(void) {
  if (!s_listening) return;
  s_listening = false;
  mic_off();
  DictionaryIterator *out;
  if (app_message_outbox_begin(&out) != APP_MSG_OK) { show_message("!", "폰 연결 안 됨"); return; }
  s_req_id++;
  dict_write_int32(out, MESSAGE_KEY_CMD, CMD_LISTEN_END);
  dict_write_int32(out, MESSAGE_KEY_REQID, s_req_id);
  if (app_message_outbox_send() != APP_MSG_OK) { show_message("!", "폰 연결 안 됨"); return; }
  show_waiting();
}

// 듣기 취소: 마이크를 끄고 폰에 녹음을 버리라고 알림
static void cancel_listening(void) {
  if (!s_listening) return;
  s_listening = false;
  mic_off();
  DictionaryIterator *out;
  if (app_message_outbox_begin(&out) == APP_MSG_OK) {
    dict_write_int32(out, MESSAGE_KEY_CMD, CMD_CANCEL);
    app_message_outbox_send();
  }
}

// 최대 듣기 시간이 지나면 자동으로 끝
static void listen_timeout(void *ctx) {
  s_listen_timer = NULL;
  finish_listening();
}

#if defined(PBL_MICROPHONE) && !defined(PBL_SDK_FROZEN)
// 폰이 마이크 스트림을 받아들임
static void mic_started(void *ctx) {
  s_mic_started = true;
  if (s_listen_layer) layer_mark_dirty(s_listen_layer);
}

// 마이크가 멈춤 (알림이 떠서 화면을 잃었거나, 폰이 거절했거나, 오류)
static void mic_stopped(MicStreamStopReason reason, void *ctx) {
  if (!s_listening) return;
  if (!s_mic_started) {
    // 폰이 처음부터 거절(마이크 권한 없음 등) → 기본 받아쓰기로 전환
    s_listening = false;
    if (s_listen_timer) { app_timer_cancel(s_listen_timer); s_listen_timer = NULL; }
    remove_if_shown(s_listen_window);
    start_dictation();
    return;
  }
  finish_listening();   // 듣던 도중 멈추면 거기까지 들은 내용으로 추가
}
#endif

static void start_listening(void) {
#if defined(PBL_MICROPHONE) && !defined(PBL_SDK_FROZEN)
  s_mic_started = false;
  MicStreamStartResult r = mic_stream_to_phone_start((MicStreamHandlers) {
    .started = mic_started,
    .stopped = mic_stopped,
  }, NULL);
  if (r != MicStreamStartOk) {
    start_dictation();        // 마이크를 쓸 수 없으면 기본 받아쓰기
    return;
  }
  s_listening = true;
  window_stack_push(s_listen_window, true);
  s_listen_timer = app_timer_register(LISTEN_MAX_MS, listen_timeout, NULL);
#else
  start_dictation();
#endif
}

// 듣기 화면 버튼: 가운데 = 끝 (왼쪽은 기본 동작으로 화면을 닫으며 취소)
static void listen_select_click(ClickRecognizerRef rec, void *ctx) {
  finish_listening();
}
static void listen_click_config(void *ctx) {
  window_single_click_subscribe(BUTTON_ID_SELECT, listen_select_click);
}

static void listen_window_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  s_listen_layer = layer_create(layer_get_bounds(root));
  layer_set_update_proc(s_listen_layer, listen_draw);
  layer_add_child(root, s_listen_layer);
  window_set_click_config_provider(window, listen_click_config);
}

// 왼쪽 버튼으로 닫히면 = 취소
static void listen_window_unload(Window *window) {
  cancel_listening();
  layer_destroy(s_listen_layer);
  s_listen_layer = NULL;
}

// =====================================================================
// 3. 등록 중(대기) 화면
//    왼쪽 버튼으로 나가도 등록은 폰·PC에서 계속 진행되고 결과는 목록에 반영된다
// =====================================================================

static void wait_draw(Layer *layer, GContext *ctx) {
  GRect b = layer_get_bounds(layer);
  int cy = b.size.h / 2;
  graphics_context_set_text_color(ctx, GColorBlack);
  graphics_draw_text(ctx, "• • •", fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD),
                     GRect(0, cy - 50, b.size.w, 30), GTextOverflowModeTrailingEllipsis,
                     GTextAlignmentCenter, NULL);
  graphics_draw_text(ctx, "등록 중…", fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD),
                     GRect(0, cy - 18, b.size.w, 30), GTextOverflowModeTrailingEllipsis,
                     GTextAlignmentCenter, NULL);
  graphics_context_set_text_color(ctx, GColorDarkGray);
  graphics_draw_text(ctx, "할 일 · 구글 캘린더", fonts_get_system_font(FONT_KEY_GOTHIC_18),
                     GRect(0, cy + 14, b.size.w, 24), GTextOverflowModeTrailingEllipsis,
                     GTextAlignmentCenter, NULL);
}

static void wait_window_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  s_wait_layer = layer_create(layer_get_bounds(root));
  layer_set_update_proc(s_wait_layer, wait_draw);
  layer_add_child(root, s_wait_layer);
}

static void wait_window_unload(Window *window) {
  s_waiting = false;
  layer_destroy(s_wait_layer);
}

// =====================================================================
// 4. 등록됨 화면 (3초 뒤 자동으로 목록으로)
// =====================================================================

static void result_draw(Layer *layer, GContext *ctx) {
  GRect b = layer_get_bounds(layer);
  int w = b.size.w - MARGIN * 4;
  int y = b.size.h / 2 - 70;

  graphics_context_set_text_color(ctx, GColorBlack);
  graphics_draw_text(ctx, "등록됨", fonts_get_system_font(FONT_KEY_GOTHIC_28_BOLD),
                     GRect(0, y, b.size.w, 34), GTextOverflowModeTrailingEllipsis,
                     GTextAlignmentCenter, NULL);
  y += 38;

  if (s_res_when[0]) {
    graphics_context_set_text_color(ctx, GColorDarkGray);
    graphics_draw_text(ctx, s_res_when, fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD),
                       GRect(MARGIN * 2, y, w, 24), GTextOverflowModeTrailingEllipsis,
                       GTextAlignmentCenter, NULL);
    y += 24;
  }

  graphics_context_set_text_color(ctx, GColorBlack);
  graphics_draw_text(ctx, s_res_title, fonts_get_system_font(FONT_KEY_GOTHIC_18),
                     GRect(MARGIN * 2, y, w, 66), GTextOverflowModeTrailingEllipsis,
                     GTextAlignmentCenter, NULL);
  y += 70;

  // 시간 없는 항목은 캘린더에 올리지 않았음을 알려 줌
  graphics_context_set_text_color(ctx, GColorDarkGray);
  graphics_draw_text(ctx, s_res_incal ? "구글 캘린더에도 등록" : "목록에만 추가 (날짜 없음)",
                     fonts_get_system_font(FONT_KEY_GOTHIC_14),
                     GRect(0, y, b.size.w, 20), GTextOverflowModeTrailingEllipsis,
                     GTextAlignmentCenter, NULL);
}

static void result_timeout(void *ctx) {
  s_result_timer = NULL;
  remove_if_shown(s_result_window);
}

static void result_window_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  s_result_layer = layer_create(layer_get_bounds(root));
  layer_set_update_proc(s_result_layer, result_draw);
  layer_add_child(root, s_result_layer);
}

static void result_window_unload(Window *window) {
  if (s_result_timer) { app_timer_cancel(s_result_timer); s_result_timer = NULL; }
  layer_destroy(s_result_layer);
}

// 등록 결과 보여 주기: 대기 화면을 내리고 등록됨 화면을 띄운 뒤 짧게 1번 진동
static void show_result(const char *title, const char *when, bool incal) {
  s_waiting = false;
  copy_str(s_res_title, sizeof(s_res_title), title);
  copy_str(s_res_when, sizeof(s_res_when), when);
  s_res_incal = incal;
  remove_if_shown(s_wait_window);
  remove_if_shown(s_result_window);
  window_stack_push(s_result_window, true);
  vibes_short_pulse();
  s_result_timer = app_timer_register(RESULT_MS, result_timeout, NULL);
}

// =====================================================================
// 5. 안내·오류 화면 ("PC 연결 안 됨" 등). 왼쪽 버튼으로 목록으로 돌아간다.
// =====================================================================

static void msg_window_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  GRect b = layer_get_bounds(root);

  s_msg_icon = text_layer_create(GRect(0, b.size.h / 2 - 60, b.size.w, 40));
  text_layer_set_font(s_msg_icon, fonts_get_system_font(FONT_KEY_GOTHIC_28_BOLD));
  text_layer_set_text_alignment(s_msg_icon, GTextAlignmentCenter);
  layer_add_child(root, text_layer_get_layer(s_msg_icon));

  s_msg_text = text_layer_create(GRect(MARGIN * 2, b.size.h / 2 - 18, b.size.w - MARGIN * 4, 100));
  text_layer_set_font(s_msg_text, fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD));
  text_layer_set_text_alignment(s_msg_text, GTextAlignmentCenter);
  layer_add_child(root, text_layer_get_layer(s_msg_text));
}

static void msg_window_unload(Window *window) {
  text_layer_destroy(s_msg_icon);
  text_layer_destroy(s_msg_text);
}

static void show_message(const char *icon, const char *text) {
  s_waiting = false;
  copy_str(s_msg_icon_buf, sizeof(s_msg_icon_buf), icon);
  copy_str(s_msg_text_buf, sizeof(s_msg_text_buf), text);
  remove_if_shown(s_listen_window);
  remove_if_shown(s_wait_window);
  remove_if_shown(s_result_window);
  remove_if_shown(s_msg_window);
  window_stack_push(s_msg_window, true);
  text_layer_set_text(s_msg_icon, s_msg_icon_buf);
  text_layer_set_text(s_msg_text, s_msg_text_buf);
}

// =====================================================================
// 폰에서 온 메시지 처리
// =====================================================================

static void inbox_received(DictionaryIterator *iter, void *ctx) {
  int status = tuple_int(iter, MESSAGE_KEY_STATUS, -1);

  // 목록 한 줄씩 받기 → 마지막 줄까지 오면 화면 목록을 바꿈
  if (status == STATUS_ITEM) {
    int total = tuple_int(iter, MESSAGE_KEY_TOTAL, 0);
    int idx = tuple_int(iter, MESSAGE_KEY_IDX, 0);
    if (total > MAX_ITEMS) total = MAX_ITEMS;
    if (total <= 0) { apply_new_list(0); return; }   // 빈 목록
    if (idx < 0 || idx >= total) return;
    if (idx == 0) s_stage_got = 0;                    // 새 목록 시작
    if (idx != s_stage_got) return;                   // 순서가 어긋나면 이 목록은 버리고 다음 목록을 기다림
    Item *it = &s_stage[idx];
    copy_str(it->id, sizeof(it->id), tuple_str(iter, MESSAGE_KEY_ITEMID));
    copy_str(it->title, sizeof(it->title), tuple_str(iter, MESSAGE_KEY_TITLE));
    copy_str(it->when, sizeof(it->when), tuple_str(iter, MESSAGE_KEY_WHEN));
    it->done = tuple_int(iter, MESSAGE_KEY_DONE, 0) == 1;
    it->wait = tuple_int(iter, MESSAGE_KEY_WAIT, 0) == 1;
    s_stage_got++;
    if (s_stage_got == total) apply_new_list(total);
    return;
  }

  // 폰이 "말이 끝났다"고 알림 → 마이크 끄고 등록 요청 (말소리가 없었으면 취소)
  if (status == STATUS_STOP_MIC) {
    if (!s_listening) return;
    const char *err = tuple_str(iter, MESSAGE_KEY_ERRMSG);
    if (err[0]) {
      cancel_listening();
      show_message("!", err);
    } else {
      finish_listening();
    }
    return;
  }

  // 아래는 "등록 중" 화면에서 기다리던 결과. 이미 나갔거나 옛 요청이면 무시
  if (!s_waiting || tuple_int(iter, MESSAGE_KEY_REQID, -1) != s_req_id) return;

  if (status == STATUS_ADDED) {
    show_result(tuple_str(iter, MESSAGE_KEY_TITLE), tuple_str(iter, MESSAGE_KEY_WHEN),
                tuple_int(iter, MESSAGE_KEY_INCAL, 0) == 1);
  } else if (status == STATUS_NO_PC) {
    show_message("!", "PC 연결 안 됨\n연결되면 자동 등록");
  } else if (status == STATUS_ERROR) {
    const char *err = tuple_str(iter, MESSAGE_KEY_ERRMSG);
    show_message("!", err[0] ? err : "등록하지 못했습니다");
  } else if (status == STATUS_INFO) {
    show_message("i", tuple_str(iter, MESSAGE_KEY_ERRMSG));
  }
}

// 폰으로 보내기 실패 (시계와 폰 사이 블루투스 문제)
static void outbox_failed(DictionaryIterator *iter, AppMessageResult reason, void *ctx) {
  if (s_waiting) show_message("!", "폰 연결 안 됨");
}

// =====================================================================
// 앱 시작·종료
// =====================================================================

static Window *make_window(WindowHandlers h) {
  Window *w = window_create();
  window_set_window_handlers(w, h);
  return w;
}

static void init(void) {
  // 폰과 주고받을 통로 열기
  app_message_register_inbox_received(inbox_received);
  app_message_register_outbox_failed(outbox_failed);
  app_message_open(1024, 1024);

  // 받아쓰기(마이크를 못 쓸 때만): 확인 화면 없이 말이 끝나면 바로 전송
  s_dictation = dictation_session_create(TEXT_MAX, dictation_done, NULL);
  if (s_dictation) dictation_session_enable_confirmation(s_dictation, false);

  s_list_window = make_window((WindowHandlers) { .load = list_window_load, .unload = list_window_unload });
  s_listen_window = make_window((WindowHandlers) { .load = listen_window_load, .unload = listen_window_unload });
  s_wait_window = make_window((WindowHandlers) { .load = wait_window_load, .unload = wait_window_unload });
  s_result_window = make_window((WindowHandlers) { .load = result_window_load, .unload = result_window_unload });
  s_msg_window = make_window((WindowHandlers) { .load = msg_window_load, .unload = msg_window_unload });

  window_stack_push(s_list_window, true);
  s_load_timer = app_timer_register(LOAD_WAIT_MS, load_timeout, NULL);
}

static void deinit(void) {
  mic_off();
  if (s_load_timer) app_timer_cancel(s_load_timer);
  if (s_dictation) dictation_session_destroy(s_dictation);
  window_destroy(s_msg_window);
  window_destroy(s_result_window);
  window_destroy(s_wait_window);
  window_destroy(s_listen_window);
  window_destroy(s_list_window);
}

int main(void) {
  init();
  app_event_loop();
  deinit();
}
