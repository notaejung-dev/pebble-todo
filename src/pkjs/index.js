// 폰(Pebble 앱 안)에서 돌아가는 부분 — "할 일" 앱
// - 시계 마이크 소리를 받아 모으고, 말이 끝나면(1.5초 조용) 시계에 마이크를 끄라고 알린다
// - 녹음을 WAV로 묶어 PC 중계 서버로 보낸다 (PC가 Soniox로 글자로 바꾸고, 제목·날짜·시간·장소로 나눠 구글 캘린더에 등록)
// - 완료·삭제도 PC로 보낸다. PC에 못 보낸 작업은 폰에 순서대로 저장했다가 다시 보낸다
// - 목록은 폰에도 저장해 두어(캐시) 앱을 열자마자 시계에 보여 준다. 원본은 PC에 있다
// (이 코드는 시계에서 "할 일" 앱이 열려 있을 때만 실행됨)
var config = require('./config');

// ---- 시계와 약속한 값 (main.c와 같아야 함) ----
var CMD_TEXT_ADD = 1;     // 시계 → 폰: 글자로 추가 (기본 받아쓰기로 만든 글자)
var CMD_LISTEN_END = 2;   // 시계 → 폰: 녹음 끝, 이 녹음으로 추가
var CMD_CANCEL = 3;       // 시계 → 폰: 듣기 취소
var CMD_DONE = 4;         // 시계 → 폰: 완료/완료 취소 (ITEMID, DONE)
var CMD_DELETE = 5;       // 시계 → 폰: 삭제 (ITEMID)
var STATUS_ITEM = 0;      // 폰 → 시계: 목록 한 줄
var STATUS_ADDED = 1;     // 폰 → 시계: 등록됨
var STATUS_NO_PC = 2;     // 폰 → 시계: PC 연결 안 됨 (저장해 두고 나중에 보냄)
var STATUS_ERROR = 3;     // 폰 → 시계: 오류
var STATUS_STOP_MIC = 4;  // 폰 → 시계: 마이크 꺼라 (ERRMSG가 있으면 말소리 없음)
var STATUS_INFO = 5;      // 폰 → 시계: 안내

// ---- 크기 제한 ----
var MAX_WATCH_ITEMS = 40;        // 시계로 보내는 최대 항목 수 (main.c의 MAX_ITEMS와 같게)
var TITLE_CHARS = 40;            // 시계로 보내는 제목 최대 글자 수 (한글 40자 ≈ 120바이트)
var MAX_AUDIO_SEC = 30;          // 녹음 최대 길이(초). 할 일은 짧게 말하므로 30초 (≈ 128만 자)
var AUDIO_STORE_LIMIT = 2500000; // 끊겼을 때 폰에 저장해 둘 녹음의 총량(문자 수, 30초 녹음 약 2개)

// ---- 말 끝 감지 (소리 크기 기준, AI 앱과 같은 값. 실기에서 조정 필요) ----
var CHUNK_MS = 100;              // 시계가 보내는 소리 한 조각 ≈ 100ms
var END_SILENCE_CHUNKS = 15;     // 말한 뒤 1.5초 조용하면 끝
var NO_SPEECH_CHUNKS = 80;       // 8초 동안 말소리가 없으면 취소
var SPEECH_MIN = 900;            // 이보다 크면 말소리로 봄
var SILENCE_MAX = 500;           // 이보다 작으면 조용한 것으로 봄

// ---- 다시 보내기 간격: 20초에서 시작해 두 배씩, 최대 2분 ----
var RETRY_FIRST_MS = 20000;
var RETRY_MAX_MS = 120000;

var WEEKDAYS = ['일', '월', '화', '수', '목', '금', '토'];

// =====================================================================
// 저장소 (Pebble 앱을 껐다 켜도 남음)
// items: 할 일 목록(캐시) / ops: PC에 아직 못 보낸 작업(순서대로)
// =====================================================================
function load(key, def) {
  try { var v = localStorage.getItem(key); return v ? JSON.parse(v) : def; } catch (e) { return def; }
}
function save(key, val) {
  try { localStorage.setItem(key, JSON.stringify(val)); return true; } catch (e) { return false; }
}
function getItems() { return load('items', []); }
function saveItems(list) { save('items', list); }
function getOps() { return load('ops', []); }
function saveOps(list) { save('ops', list); }

// 번호 만들기 (항목 번호·작업 번호. PC가 같은 작업을 두 번 처리하지 않게 하는 용도도 겸함)
function newId() {
  return Date.now().toString(36) + Math.random().toString(36).substring(2, 8);
}

// 지금 한국 시각을 "2026-12-06T10:32:00+09:00" 모양으로 (말한 시각 기준으로 "내일"을 계산하게 PC에 전달)
function nowKst() {
  var d = new Date(Date.now() + 9 * 3600000);
  function p(n) { return (n < 10 ? '0' : '') + n; }
  return d.getUTCFullYear() + '-' + p(d.getUTCMonth() + 1) + '-' + p(d.getUTCDate()) + 'T' +
         p(d.getUTCHours()) + ':' + p(d.getUTCMinutes()) + ':' + p(d.getUTCSeconds()) + '+09:00';
}

// =====================================================================
// 목록 정리: 정렬, 시계에 보여 줄 날짜 글자
// =====================================================================

// "2026-12-07", "14:00" → "12/7(월) 14:00" (올해가 아니면 앞에 연도)
function whenLabel(it) {
  if (it.failed) return '등록 실패';
  if (it.wait) return '등록 대기';
  if (!it.date) return '';
  var m = /^(\d{4})-(\d{2})-(\d{2})$/.exec(it.date);
  if (!m) return it.date;
  var y = +m[1], mo = +m[2], d = +m[3];
  var wd = WEEKDAYS[new Date(Date.UTC(y, mo - 1, d)).getUTCDay()];
  var thisYear = new Date(Date.now() + 9 * 3600000).getUTCFullYear();
  var s = (y !== thisYear ? y + '/' : '') + mo + '/' + d + '(' + wd + ')';
  if (it.time) s += ' ' + it.time;
  return s;
}

// 정렬 순서: 안 한 일 먼저 → (날짜 있는 것: 날짜·시간 순 → 날짜 없는 것 → 등록 대기·실패) → 완료한 일은 맨 아래
function group(it) {
  if (it.wait || it.failed) return 2;
  return it.date ? 0 : 1;
}
function sortItems(list) {
  return list.slice().sort(function (a, b) {
    if (!!a.done !== !!b.done) return a.done ? 1 : -1;
    var ga = group(a), gb = group(b);
    if (ga !== gb) return ga - gb;
    var da = (a.date || '') + ' ' + (a.time || ''), db = (b.date || '') + ' ' + (b.time || '');
    if (da !== db) return da < db ? -1 : 1;
    return (a.createdAt || '') < (b.createdAt || '') ? -1 : 1;
  });
}

// 글자 수 자르기 (이모지 등 2칸짜리 글자를 반으로 쪼개지 않음)
function cut(text, n) {
  text = text || '';
  if (text.length <= n) return text;
  var end = n - 1;
  var code = text.charCodeAt(end - 1);
  if (code >= 0xD800 && code <= 0xDBFF) end -= 1;
  return text.substring(0, end) + '…';
}

// PC에서 받은 항목을 폰 저장 모양으로
function fromPc(p) {
  return { id: p.id, title: p.title || '(제목 없음)', date: p.date || null, time: p.time || null,
           location: p.location || null, done: !!p.done, inCal: !!p.in_calendar,
           createdAt: p.created_at || '', wait: false, failed: false };
}

function findItem(list, id) {
  for (var i = 0; i < list.length; i++) if (list[i].id === id) return i;
  return -1;
}

// =====================================================================
// 시계로 보내기 (한 번에 하나씩 순서대로. 실패하면 한 번 더 시도)
// =====================================================================
var outQ = [];
var sending = false;
var listVersion = 0;   // 목록을 새로 보낼 때마다 올림 → 줄을 덜 보낸 옛 목록은 건너뜀

function send(msg, version) {
  outQ.push({ msg: msg, version: version, tries: 0 });
  pump();
}
function pump() {
  if (sending) return;
  // 옛 목록 조각은 버림
  while (outQ.length && outQ[0].version !== undefined && outQ[0].version !== listVersion) outQ.shift();
  if (!outQ.length) return;
  sending = true;
  var w = outQ[0];
  Pebble.sendAppMessage(w.msg,
    function () { outQ.shift(); sending = false; pump(); },
    function () {
      w.tries++;
      if (w.tries >= 2) outQ.shift();
      sending = false;
      setTimeout(pump, 300);
    });
}

function sendStatus(reqId, status, errMsg) {
  var msg = { REQID: reqId || 0, STATUS: status };
  if (errMsg) msg.ERRMSG = cut(errMsg, 100);
  send(msg);
}

// 목록 전체를 시계로 보냄 (한 줄씩). 이전에 보내던 목록이 있으면 그만두고 새로 보냄
function pushList() {
  var list = sortItems(getItems()).slice(0, MAX_WATCH_ITEMS);
  listVersion++;
  var v = listVersion;
  if (list.length === 0) {
    send({ STATUS: STATUS_ITEM, IDX: 0, TOTAL: 0 }, v);
    return;
  }
  list.forEach(function (it, i) {
    send({ STATUS: STATUS_ITEM, IDX: i, TOTAL: list.length, ITEMID: it.id,
           TITLE: cut(it.title, TITLE_CHARS), WHEN: whenLabel(it),
           DONE: it.done ? 1 : 0, WAIT: (it.wait || it.failed) ? 1 : 0 }, v);
  });
}

// =====================================================================
// 녹음 → WAV(base64) 만들기 (AI 앱과 같음)
// =====================================================================
var B64 = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
function toBase64(bytes) {
  var out = '';
  var i;
  for (i = 0; i + 2 < bytes.length; i += 3) {
    var n = (bytes[i] << 16) | (bytes[i + 1] << 8) | bytes[i + 2];
    out += B64[(n >> 18) & 63] + B64[(n >> 12) & 63] + B64[(n >> 6) & 63] + B64[n & 63];
  }
  var rest = bytes.length - i;
  if (rest === 1) {
    var a = bytes[i] << 16;
    out += B64[(a >> 18) & 63] + B64[(a >> 12) & 63] + '==';
  } else if (rest === 2) {
    var b = (bytes[i] << 16) | (bytes[i + 1] << 8);
    out += B64[(b >> 18) & 63] + B64[(b >> 12) & 63] + B64[(b >> 6) & 63] + '=';
  }
  return out;
}

// 16비트 모노 PCM 조각들을 WAV 파일 하나로 묶는다
function makeWavBase64(chunks, sampleRate) {
  var total = 0;
  chunks.forEach(function (c) { total += c.length; });
  var dataBytes = total * 2;
  var buf = new Uint8Array(44 + dataBytes);
  var dv = new DataView(buf.buffer);
  function str(off, s) { for (var k = 0; k < s.length; k++) buf[off + k] = s.charCodeAt(k); }
  str(0, 'RIFF'); dv.setUint32(4, 36 + dataBytes, true); str(8, 'WAVE');
  str(12, 'fmt '); dv.setUint32(16, 16, true); dv.setUint16(20, 1, true); dv.setUint16(22, 1, true);
  dv.setUint32(24, sampleRate, true); dv.setUint32(28, sampleRate * 2, true);
  dv.setUint16(32, 2, true); dv.setUint16(34, 16, true);
  str(36, 'data'); dv.setUint32(40, dataBytes, true);
  var off = 44;
  chunks.forEach(function (c) {
    for (var k = 0; k < c.length; k++) { dv.setInt16(off, c[k], true); off += 2; }
  });
  return toBase64(buf);
}

// 소리 한 조각의 세기(제곱평균제곱근)
function loudness(samples) {
  if (!samples.length) return 0;
  var sum = 0;
  for (var k = 0; k < samples.length; k++) sum += samples[k] * samples[k];
  return Math.sqrt(sum / samples.length);
}

// =====================================================================
// PC 중계 서버 호출
// 결과: 'ok' 성공 / 'offline' PC에 닿지 못함 / 'timeout' 너무 늦음 / 'error' PC가 오류를 돌려줌
// =====================================================================
function callPc(method, path, body, done) {
  var xhr = new XMLHttpRequest();
  xhr.open(method, config.SERVER_URL + path, true);
  xhr.setRequestHeader('Content-Type', 'application/json');
  xhr.setRequestHeader('X-Token', config.TOKEN);
  xhr.timeout = config.TIMEOUT_MS;
  var finished = false;
  function finish(kind, data) { if (!finished) { finished = true; done(kind, data); } }
  xhr.onload = function () {
    var data = null;
    try { data = JSON.parse(xhr.responseText); } catch (e) {}
    if (xhr.status === 200 && data && !data.error) finish('ok', data);
    else if (xhr.status === 0) finish('offline');
    else finish('error', (data && data.error) || ('PC 서버 오류 ' + xhr.status));
  };
  xhr.onerror = function () { finish('offline'); };
  xhr.ontimeout = function () { finish('timeout'); };
  xhr.send(body ? JSON.stringify(body) : null);
}

// 작업 하나를 PC로 보냄
function sendOp(op, done) {
  if (op.op === 'add') {
    var body = { id: op.id, said_at: op.saidAt };
    if (op.audio) body.audio_wav_b64 = op.audio; else body.text = op.text;
    callPc('POST', '/todo/add', body, done);
  } else if (op.op === 'done') {
    callPc('POST', '/todo/done', { id: op.id, done: op.done }, done);
  } else {
    callPc('POST', '/todo/delete', { id: op.id }, done);
  }
}

// =====================================================================
// 작업 대기열: 순서대로 하나씩 PC로 보냄. PC에 닿지 못하면 멈추고 나중에 다시
// =====================================================================
var busyOpId = null;     // 지금 PC로 보내는 중인 작업 번호
var retryTimer = null;
var retryDelay = RETRY_FIRST_MS;

function scheduleRetry() {
  if (retryTimer || getOps().length === 0) return;
  retryTimer = setTimeout(function () { retryTimer = null; flush(); }, retryDelay);
  retryDelay = Math.min(retryDelay * 2, RETRY_MAX_MS);
}

function removeOp(opId) {
  saveOps(getOps().filter(function (o) { return o.opId !== opId; }));
}

// 녹음이 든 작업의 총량이 한도를 넘으면 오래된 녹음부터 버리고 그 항목을 "등록 실패"로 표시
// (보내는 중인 것과 방금 넣은 것(keepOpId)은 버리지 않음)
function dropOldestAudio(ops, keepOpId) {
  for (var j = 0; j < ops.length; j++) {
    if (ops[j].audio && ops[j].opId !== busyOpId && ops[j].opId !== keepOpId) {
      var dropped = ops.splice(j, 1)[0];
      markFailed(dropped.id, '저장 공간 부족으로 녹음을 버렸습니다');
      return true;
    }
  }
  return false;
}
function audioSize(ops) {
  var n = 0;
  ops.forEach(function (o) { if (o.audio) n += o.audio.length; });
  return n;
}

// 작업을 대기열 끝에 넣음. 폰 저장소에 못 넣으면 false
function addOp(op) {
  op.opId = newId();
  var ops = getOps();
  ops.push(op);
  while (audioSize(ops) > AUDIO_STORE_LIMIT && dropOldestAudio(ops, op.opId)) {}
  // 저장소가 꽉 차서 실패하면 오래된 녹음을 더 버리고 다시 시도
  while (!save('ops', ops)) {
    if (!dropOldestAudio(ops, op.opId)) return false;
  }
  return true;
}

function markFailed(id, why) {
  var items = getItems();
  var i = findItem(items, id);
  if (i < 0) return;
  items[i].wait = false;
  items[i].failed = true;
  items[i].title = '(등록 실패) ' + (why || '');
  saveItems(items);
}

// 시계가 기다리는 추가 작업들에 "PC 연결 안 됨"(또는 늦어짐) 알리기 (작업마다 한 번만)
function notifyWaiting(kind) {
  var ops = getOps();
  var changed = false;
  ops.forEach(function (o) {
    if (o.op === 'add' && o.watchReq && !o.notified) {
      o.notified = true;
      changed = true;
      if (kind === 'timeout') sendStatus(o.watchReq, STATUS_INFO, '등록이 늦어집니다. 끝나면 목록에 반영됩니다');
      else sendStatus(o.watchReq, STATUS_NO_PC);
    }
  });
  if (changed) saveOps(ops);
}

// 성공한 작업 결과를 목록에 반영
function applyOk(op, data) {
  var items = getItems();
  var i = findItem(items, op.id);
  if (op.op === 'add') {
    // 등록이 끝나기 전에 시계에서 지웠으면 다시 넣지 않음 (뒤에 삭제 작업이 이미 줄 서 있음)
    if (i < 0 || !data.item) return;
    var it = fromPc(data.item);
    it.done = items[i].done;          // 기다리는 동안 완료로 바꿨으면 그 상태 유지 (뒤의 완료 작업이 PC에도 반영)
    items[i] = it;
    saveItems(items);
    if (op.watchReq && !op.notified) {
      send({ REQID: op.watchReq, STATUS: STATUS_ADDED, TITLE: cut(it.title, TITLE_CHARS),
             WHEN: whenLabel(it), INCAL: it.inCal ? 1 : 0 });
    }
  } else if (op.op === 'done' && data.item && i >= 0) {
    var cur = fromPc(data.item);
    cur.done = items[i].done;         // 화면의 최신 상태 유지
    items[i] = cur;
    saveItems(items);
  }
}

// PC가 거절한 작업 처리
function applyError(op, msg) {
  if (op.op === 'add') {
    markFailed(op.id, msg);
    if (op.watchReq && !op.notified) sendStatus(op.watchReq, STATUS_ERROR, msg);
  }
  // 완료·삭제 오류(예: PC에 없는 항목)는 버리고, 대기열이 비면 PC 목록으로 다시 맞춘다
}

function flush() {
  if (busyOpId) return;
  var ops = getOps();
  if (ops.length === 0) { refreshFromPc(); return; }
  var op = ops[0];
  busyOpId = op.opId;
  sendOp(op, function (kind, data) {
    busyOpId = null;
    var cur = getOps().filter(function (o) { return o.opId === op.opId; })[0] || op;
    if (kind === 'ok') {
      retryDelay = RETRY_FIRST_MS;
      applyOk(cur, data);
      removeOp(op.opId);
      pushList();
      flush();
    } else if (kind === 'error') {
      applyError(cur, data);
      removeOp(op.opId);
      pushList();
      flush();
    } else {
      notifyWaiting(kind);
      pushList();
      scheduleRetry();
    }
  });
}

// 대기열이 비었을 때 PC의 목록을 받아 와서 폰 목록을 맞춘다 (등록 실패 표시는 폰에만 있으므로 유지)
function refreshFromPc() {
  callPc('GET', '/todo/list', null, function (kind, data) {
    if (kind !== 'ok' || !data.items || getOps().length > 0 || busyOpId) return;
    var local = getItems();
    var next = data.items.map(fromPc).concat(local.filter(function (x) { return x.failed; }));
    var before = JSON.stringify(sortItems(local));
    saveItems(next);
    if (JSON.stringify(sortItems(next)) !== before) pushList();   // 달라졌을 때만 시계로 다시 보냄
  });
}

// =====================================================================
// 시계에서 온 요청: 추가·완료·삭제
// =====================================================================

// 새 항목 추가 (녹음 또는 글자). PC 결과가 오기 전에는 "등록 대기"로 목록에 보임
function addItem(watchReq, audio, text, saidAt) {
  var id = newId();
  var items = getItems();
  items.push({ id: id, title: text ? text : '(음성 메모)', date: null, time: null, location: null,
               done: false, wait: true, failed: false, createdAt: saidAt });
  saveItems(items);
  var ok = addOp({ op: 'add', id: id, audio: audio || null, text: text || null, saidAt: saidAt,
                   watchReq: watchReq, notified: false });
  if (!ok) {
    markFailed(id, '폰 저장 공간 부족');
    sendStatus(watchReq, STATUS_ERROR, '폰 저장 공간이 부족해 등록하지 못했습니다');
    pushList();
    return;
  }
  flush();
}

// 완료/완료 취소
function setDone(id, done) {
  var items = getItems();
  var i = findItem(items, id);
  if (i < 0) return;
  items[i].done = !!done;
  saveItems(items);
  if (items[i].failed) { pushList(); return; }      // 등록 실패 항목은 폰에만 있음
  // 아직 안 보낸 같은 항목의 완료 작업이 있으면 값만 바꿈
  var ops = getOps();
  var merged = false;
  ops.forEach(function (o) {
    if (o.op === 'done' && o.id === id && o.opId !== busyOpId) { o.done = !!done; merged = true; }
  });
  if (merged) saveOps(ops); else addOp({ op: 'done', id: id, done: !!done });
  pushList();
  flush();
}

// 삭제 (캘린더 일정도 PC가 함께 지움)
function deleteItem(id) {
  var items = getItems();
  var i = findItem(items, id);
  if (i < 0) return;
  var it = items[i];
  items.splice(i, 1);
  saveItems(items);

  var ops = getOps();
  var addPending = ops.some(function (o) { return o.op === 'add' && o.id === id; });
  var addInFlight = ops.some(function (o) { return o.op === 'add' && o.id === id && o.opId === busyOpId; });
  // 아직 안 보낸 이 항목의 작업은 모두 취소 (보내는 중인 것은 그대로 둠)
  saveOps(ops.filter(function (o) { return o.id !== id || o.opId === busyOpId; }));

  if (it.failed || (addPending && !addInFlight)) {
    // PC에 등록된 적 없는 항목 → 폰에서만 지우면 끝
  } else {
    addOp({ op: 'delete', id: id });
  }
  pushList();
  flush();
}

// =====================================================================
// 시계 마이크 소리 받기 (AI 앱과 같은 방식)
// =====================================================================
var rec = null;   // 지금 받고 있는 녹음

function newRecording(sampleRate) {
  return { rate: sampleRate || 16000, chunks: [], count: 0, speech: false, silent: 0,
           stopSent: false, streamDone: false, endReq: null, cancelled: false, done: false,
           saidAt: nowKst() };
}

// 시계에 "마이크 꺼라" 알리기 (한 번만)
function askWatchToStop(r, errMsg) {
  if (r.stopSent) return;
  r.stopSent = true;
  sendStatus(0, STATUS_STOP_MIC, errMsg);
}

Pebble.addEventListener('audiostreamstart', function (e) {
  rec = newRecording(e.sampleRate);
});

Pebble.addEventListener('audiostream', function (e) {
  if (!rec || rec.cancelled) return;
  var samples = new Int16Array(e.data);
  if (rec.count * CHUNK_MS < MAX_AUDIO_SEC * 1000) rec.chunks.push(samples);
  rec.count++;

  // 말 끝 감지: 말소리가 나온 뒤 1.5초 조용하면 끝
  var level = loudness(samples);
  if (level > SPEECH_MIN) { rec.speech = true; rec.silent = 0; }
  else if (level < SILENCE_MAX) { rec.silent++; }
  if (rec.speech && rec.silent >= END_SILENCE_CHUNKS) askWatchToStop(rec);
  if (!rec.speech && rec.count >= NO_SPEECH_CHUNKS) {
    rec.cancelled = true;
    askWatchToStop(rec, '말소리가 들리지 않았습니다');
  }
  if (rec.count * CHUNK_MS >= MAX_AUDIO_SEC * 1000) askWatchToStop(rec);   // 최대 길이
});

Pebble.addEventListener('audiostreamstop', function () {
  if (!rec) return;
  rec.streamDone = true;
  if (rec.endReq) finishRecording(rec);
});

// 녹음이 끝나고(소리 다 받음) 시계가 "이걸로 추가해" 하면 → 추가 작업으로
function finishRecording(r) {
  if (r.done || r.cancelled || !r.endReq) return;
  r.done = true;
  if (rec === r) rec = null;
  var reqId = r.endReq.REQID;
  if (r.chunks.length === 0) { sendStatus(reqId, STATUS_ERROR, '녹음된 소리가 없습니다'); return; }
  addItem(reqId, makeWavBase64(r.chunks, r.rate), null, r.saidAt);
}

// 녹음 끝 (가운데 버튼 또는 폰의 "마이크 꺼라"에 따라 시계가 보냄)
function listenEnd(p) {
  var r = rec;
  if (!r || r.cancelled) {
    sendStatus(p.REQID, STATUS_ERROR, '녹음된 소리가 없습니다');
    return;
  }
  r.endReq = p;
  if (r.streamDone) finishRecording(r);
  // 소리 끝 신호가 오지 않을 때를 대비해 2초 뒤에는 받은 데까지로 진행
  setTimeout(function () { r.streamDone = true; finishRecording(r); }, 2000);
}

Pebble.addEventListener('appmessage', function (e) {
  var p = e.payload;
  if (p.CMD === CMD_LISTEN_END) listenEnd(p);
  else if (p.CMD === CMD_TEXT_ADD) addItem(p.REQID, null, p.TEXT, nowKst());
  else if (p.CMD === CMD_DONE) setDone(p.ITEMID, p.DONE === 1);
  else if (p.CMD === CMD_DELETE) deleteItem(p.ITEMID);
  else if (p.CMD === CMD_CANCEL) {
    if (rec && !rec.endReq) { rec.cancelled = true; rec = null; }   // 듣는 중 취소 → 녹음 버림
  }
});

// 앱이 열릴 때: 저장된 목록을 바로 시계로 보내고, 못 보낸 작업을 다시 보내기 시작
// (시계는 새로 켜졌으므로 예전 "등록 중" 화면은 없음 → 시계에 결과를 알릴 필요 없음)
Pebble.addEventListener('ready', function () {
  var ops = getOps();
  ops.forEach(function (o) { o.watchReq = 0; o.notified = true; });
  saveOps(ops);
  pushList();
  flush();
});
