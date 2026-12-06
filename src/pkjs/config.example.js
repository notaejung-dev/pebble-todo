// PC 중계 서버 접속 정보 ("AI" 앱과 같은 PC 서버를 쓴다)
module.exports = {
  // 집 PC 중계 서버 주소 (Tailscale 주소). 끝에 / 없이.
  SERVER_URL: 'https://YOUR-PC.YOUR-TAILNET.ts.net',
  // PC 중계 서버와 같게 맞추는 비밀번호. 다른 사람이 주소를 알아도 못 쓰게 막는다.
  TOKEN: 'CHANGE-ME',
  // PC 응답을 기다리는 최대 시간(밀리초). 음성 인식 + 일정 분석 + 캘린더 등록을 고려해 1분.
  TIMEOUT_MS: 60000
};
