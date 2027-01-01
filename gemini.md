# PassBk — gemini.md

암호 해제 전용 프로그램 (EasyZip에서 분리, 2026-12-02).
John the Ripper(1.9.1-ce) + hashcat(GPU)을 내장 드라이버로 사용해 ZIP/RAR/7z/PDF/Excel/PowerPoint/Word/EasyCrypt(.ezc) 암호를 찾는다.

## 최우선 원칙
1. **코딩 전 계획 먼저 제시** — 수정 전에 무엇을 바꿀지 사용자에게 먼저 설명한다.
2. **실수 기록** — 수정 후 실수/교훈을 이 파일에 즉시 기록한다.

## 프로젝트
- 위치: `D:\coding\visualstudio\passbk`
- C++ Win32 (Unicode, C++20), MSVC v143, x64 전용.
- 버전: v1.0.0 (신규 프로그램).
- 데이터 폴더: `%LOCALAPPDATA%\PassBk\` (John, Wordlists, session).
- **이름 변경 (2026-12-02, 사용자 지시: "break는 너무 쎄니까 passbk로 변경해줘")**: PassBreak → PassBk (프로그램 이름 + 프로젝트 폴더 `passbreak` → `passbk` + 네임스페이스 + exe + Setup + 데이터 폴더). 옛 데이터 폴더(`%LOCALAPPDATA%\PassBreak`)는 첫 실행 때 통째로 `%LOCALAPPDATA%\PassBk`로 옮김 (JtR/사전 재다운로드 방지).
- 소스 구조: `src\main.cpp`, `src\core\` (HttpDownload, JohnCracker, SevenZipHelper, WordlistManager), `src\ui\` (CrackPasswordDlg), `res\` (PassBk.rc, resource.h), `tools\7za.exe` (번들용).

## 빌드
- 절대 경로 MSBuild: `"C:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe" passbk.sln /p:Configuration=Release /p:Platform=x64`
- 빌드 전 실행 중인 passbk.exe를 taskkill (LNK1104 함정).
- 빌드 출력: `bin\Release\PassBk.exe` + `7za.exe` (post-build에서 tools\7za.exe 복사).
- 빌드 로그는 `D:\tmp\`에 (프로젝트 폴더나 D: 루트에 쌓지 말 것).

## 설치 파일 (`dist\`) 및 서버 배포
- **빌드하면 무조건 `dist\`에 설치 파일과 압축본 2종(`PassBk_v<버전>_Setup.exe`, `PassBk_v<버전>_Setup.zip`)을 함께 만들 것** (포터블 생성 금지, 구버전 삭제).
- 원스톱 패키징: `PassBk.exe` + `7za.exe`(PDB 제외) 스테이징 후 `& "D:\coding\visualstudio\package_dist.ps1" -InputPath "<스테이징_폴더>" -ProjectDir "D:\coding\visualstudio\passbk" -Name "PassBk" -Version "<버전>" -MainExe "PassBk.exe"`
- **자동 업데이트 버전 동기화**: 버전을 올릴 때 `res\PassBk.rc`(`ProductVersion`)와 `src\ui\CrackPasswordDlg.cpp`의 `AiOpenUpdater::CheckAndUpdateAsync(..., L"passbk", L"PassBk", L"<버전>")` 버전을 함께 갱신할 것.
- **통합 서버 배포 (`https://ai-open.kr/programs/`)**: `& "D:\coding\visualstudio\deploy_programs.ps1"` 실행하여 업로드·`index.html`·`versions.json` 자동 갱신. **주의 (2026-12-23)**: 이 스크립트를 그대로 돌리면 수동 등록한 TailRemote 파일이 서버에서 지워질 수 있어, PassBk만 올릴 땐 수동 업로드(다운로드 파일 + index.html 카드 + versions.json + 구버전 삭제)할 것. 수동 scp 업로드 후에는 반드시 `chmod 644` — VM에서 가져온 파일은 600 권한이라 Caddy(caddy 사용자)가 못 읽고, try_files 폴백으로 index.html이 200으로 내려간다 (v1.3.7 + EasyZip v1.4.9에서 실제로 발생, 라이브 해시 대조로 발견). 라이브 확인은 200만이 아니라 Content-Type/크기/해시까지 볼 것.

## 동작 원리 (ZipRipper 방식)
- John the Ripper는 Setup에 안 넣음 — 첫 사용 때 GitHub(openwall/john-packages)에서 `winX64_1_JtR.7z`를 받아 `%LOCALAPPDATA%\PassBk\John\`에 푼다 (약 28MB 다운로드, 122MB 전개).
- 해시 추출: ZIP/RAR은 컴파일된 `zip2john.exe`/`rar2john.exe` (Perl 불필요). 7z/PDF는 `7z2john.pl`/`pdf2john.pl`이라 Strawberry Perl 포터블을 그때만 따로 받는다.
- 사전은 별도 다운로드 (Setup에 안 넣음): Cyclone(667MB, download.weakpass.com) / RockYou(133MB, GitHub) / 직접 선택. 저장 위치 `%LOCALAPPDATA%\PassBk\Wordlists\`.
- JtR 기본 사전(password.lst)은 JtR에 딸려 있어서 다운로드 없이 바로 쓸 수 있다.
- 진행 표시: 사전 모드는 사전 이름+규칙, 무차별 대입은 현재 자리수+문자 종류 ("어떤 수준" 표시). 시도 횟수/속도/경과/예상 시간 표시. 찾으면 "이 암호로 압축 풀기" (7za.exe로 해제).
- EasyCrypt(.ezc, v1.3.7): 헤더에 SHA-512(암호 CP_ACP 바이트+솔트 16B)가 평문으로 들어 있어, 해시 추출은 네이티브로 `$ezc$<sha512hex>:<salthex>`를 쓰고 hashcat GPU 모드 1710(sha512($pass.$salt), `--hex-salt`)으로 탐색한다. 솔트가 랜덤 바이너리라 JtR 폴백 없음 — hashcat 다운로드 실패 시 오류로 중단하고, .ezc는 JtR 다운로드 자체를 건너뛴다. 찾으면 "EasyCrypt 암호해제" 버튼으로 원본 파일 복원 (`.ezc`만 벗긴 이름, 이미 있으면 `_암호해제` 삽입, 무결성 검사 통과 후에만 이동).

## 버전 기록
### v1.0.0 (2026-12-02)
- 신규 프로그램. EasyZip v1.5.0으로 통합하려다 분리 결정 (사용자 지시).
- EasyZip은 v1.4.1로 되돌림 (git checkout + 새 파일 삭제 + 클린 리빌드).
- 기능: 도구 메뉴 대신 단독 실행. 파일 선택 → 사전/무차별 대입 → 찾은 암호로 7za 해제.
- **테스트 완료 (2026-12-02)**: 콘솔 하네스(pbtest.exe)로 전체 체인 검증 — JtR 다운로드(27MB) → `%LOCALAPPDATA%\PassBk\John\` 전개 → 해시 추출 → 기본 사전(password.lst) 탐색 → **암호 "dragon" 1초 만에 찾음**. 7za로 해당 암호 해제 검증 완료 ("Everything is Ok"). PassBk.exe 357,888 bytes, PassBkSetup.exe 2,750,608 bytes, PassBkSetup.zip 2,508,280 bytes.

## v1.1.0 — John the Ripper 업데이트 기능 (2026-12-02)
- **요청**: "john the ripper는 다운받고 사전을 별도 다운하라고, john the ripper 업데이트 기능까지 넣을수있나?" — JtR은 첫 사용 시 다운로드, 사전은 별도 다운로드(기존 설계 유지) + 업데이트 기능 추가.
- **동작**: 창 아래쪽에 "John the Ripper: v1.9.1-ce 설치됨" 표시 + "업데이트 확인" 버튼. 누르면 GitHub API(`openwall/john-packages/releases/latest`)로 최신 릴리즈 확인 → 같으면 "이미 최신 버전입니다" → 다르면 "새 버전이 있습니다. 현재: vX / 최신: vY. 지금 업데이트할까요?" 확인 후 다운로드+교체. **찾은 암호 기록(john.pot)과 세션 파일(.rec/.log)은 보존**하고, 실패 시 기존 폴더로 롤백(JtR.old). 설치 버전은 `%LOCALAPPDATA%\PassBk\John\version.txt`에 기록 (없는 기존 설치는 v1.9.1-ce로 간주).
- **주의**: 현재 최신 릴리즈는 v1.9.1-ce(2025-02-01)로 이미 설치된 버전과 같음 — 업데이트 기능은 새 릴리즈가 나왔을 때 동작함. **테스트 완료**: 콘솔 하네스로 `CheckForUpdate` 검증 — 설치 버전 v1.9.1-ce / 최신 v1.9.1-ce / up-to-date YES, 에셋 URL 정상. 업데이트 중에는 시작 버튼 잠금 (john.exe 교체 중 탐색 시작 방지).
- **빌드**: PassBk.exe 378,880 bytes, v1.1.0.0. Setup: `PassBkSetup.exe` 2,927,448 bytes + `PassBkSetup.zip` 2,683,312 bytes (프로젝트 폴더).

## v1.1.1 — 설치 시 창 2번 + 프로세스 잔존 수정 + PassBk로 이름 변경 (2026-12-02)
- **증상 (사용자 보고)**: 설치 시 프로그램 창이 2번 뜨고, 창을 닫았는데도 재설치 때 "프로세스가 있다"고 나옴.
- **⭐ 원인 (확인됨)**: easyinstall은 설치 중 모든 프로그램에 `"<exe>" --register`를 실행함 (파일 연결 등록용, 최대 5초 대기). 그런데 PassBk(구 PassBreak)의 wWinMain은 `--register`를 몰라서 인자를 압축 파일 경로로 착각하고 암호 해제 창을 띄움. 그래서 설치 중 --register 인스턴스 창 1개 + 설치 완료 후 "지금 실행" 인스턴스 창 1개 = 2개가 뜸. 두 창이 같은 위치(DS_CENTER)에 겹쳐서 하나만 닫고 다른 하나가 남아 있으면 재설치 때 실행 중 프로세스 감지에 걸림.
- **수정**: (1) wWinMain에서 `--register`면 창을 띄우지 않고 즉시 종료 (PassBk는 등록할 파일 연결/셸 확장이 없음). `--`로 시작하는 인자는 파일 경로로 취급하지 않음. (2) 중복 실행 방지 뮤텍스 추가 (`PassBk_SingleInstance_2026`) — 이미 떠 있으면 기존 창을 앞으로 가져오고 새 인스턴스는 종료.
- **이름 변경**: PassBreak → PassBk (위 "프로젝트" 항목 참조). 데이터 폴더 자동 마이그레이션 포함.
- **마이그레이션 로직 수정 (같은 날)**: 첫 버전은 "새 폴더가 없을 때만 옛 폴더를 옮김" 조건이라, 새 폴더가 이미 비어 있게 만들어진 경우 마이그레이션이 안 됨 (migtest로 확인: version '' / john.exe NO). 조건을 "새 위치에 john.exe가 없고 옛 위치에 있으면"으로 바꾸고, 비어 있는 새 John/Wordlists는 지운 뒤 옮김. migtest 재검증: version 'v1.9.1-ce' / john.exe YES, 옛 폴더 소멸 확인.
- **빌드**: PassBk.exe 382,464 bytes, v1.1.1.0. Setup: `PassBkSetup.exe` 2,913,722 bytes + `PassBkSetup.zip` 2,670,790 bytes (프로젝트 폴더).
- **GitHub**: Repo `endingx81/passbk` (public), 브랜치 `main`, HEAD 311d24a. 태그 v1.1.1, 릴리즈 id 465853847 (에셋 2개). git 명령은 사용자 명시 지시 없이 금지 (이번 연결·릴리즈는 사용자 지시로 수행).
- **참고**: 기존에 설치된 구 PassBreak(C:\Program Files\PassBreak)는 새 설치와 폴더가 달라서 그대로 남음 — Windows 설정에서 제거해야 함.
- JtR 1.9.1-ce + Cyclone/RockYou 사전 온디맨드 다운로드.

## v1.1.2 — 무차별 대입 옵션 활성화 + 찾은 암호 인식 + 프로그램 아이콘 (2026-12-02)
- **증상 (사용자 보고)**: (1) "무차별 대입으로 찾기"를 눌러도 숫자/소문자/대문자/기호/길이 옵션이 활성화 안 됨. (2) 찾기했는데 "찾았다"고 나오는데 "no password"라고 나오고 실제로 못 찾음. (3) 프로그램 아이콘 없음.
- **⭐ 원인 1 (확인됨 — --show 파서 버그)**: `JohnCracker::RefreshFoundPassword`가 `john --show` 출력을 `<name>:<password>:<uid>:...` (콜론 2개)로만 가정하고, 콜론이 2개 미만인 줄은 건너뜀. 그런데 JtR 1.9.1-ce는 ZIP(pkzip) 해시를 찾으면 `--show`에 `test.zip:dragon`처럼 **콜론 1개**로 출력함 (PC에서 직접 재현 확인: `john --show` 출력이 `test.zip:dragon` + `1 password hash cracked, 0 left`). 그래서 ZIP 암호를 찾아놓고도 프로그램은 "못 찾음"으로 처리함. 참고: 사용자 john.pot에는 하네스 테스트 때 찾은 "dragon" 1건만 있고, 사용자 압축파일 해시는 크랙된 적이 없음 — 즉 사용자 파일은 아직 못 찾은 상태였음.
- **수정 1**: 파서를 두 가지 형식 모두 처리하게 변경 — 콜론 1개면 나머지 전체가 암호, 콜론 2개 이상이면 첫 번째~두 번째 콜론 사이가 암호. 헤더/요약 줄은 건너뜀 ("Using default input encoding: UTF-8"에도 콜론이 있어서 반드시 제외해야 함, "Session"/"Loaded"/"Will run"/"Press"/"Node" 시작 줄 + "password hash" 포함 줄 제외).
- **원인 2 (무차별 대입 옵션 — 코드상 정상, 방어적 수정)**: `UpdateModeControls` + 라디오 BN_CLICKED 처리는 코드 검토상 정상이었고, 설치된 exe 해시도 소스와 일치함. 재현이 안 되는 GUI 동작이라 원인을 단정할 수 없어, 라디오 핸들러에서 `CheckDlgButton`으로 두 라디오의 체크 상태를 직접 맞춘 뒤 `UpdateModeControls`를 부르게 변경 — 자동 전환(BS_AUTORADIOBUTTON)에만 의존하지 않음.
- **수정 3 (아이콘)**: 프로그램 아이콘이 아예 없었음 (.rc에 ICON 리소스 없음, WM_SETICON 없음). 금색 열린 자물쇠+열쇠/파란 배경 아이콘 생성 (16/32/48/256 .ico) → `res\PassBk.ico` 추가, `IDI_PASSBK_ICON` (201) 정의, `OnInit`에서 WM_SETICON(ICON_BIG/SMALL) 설정. exe 파일 아이콘(탐색기/바탕화면)은 .rc의 첫 ICON 리소스로 자동 적용됨.
- **빌드**: PassBk.exe 433,664 bytes, v1.1.2.0. Setup: `PassBkSetup.exe` 2,940,980 bytes + `PassBkSetup.zip` 2,698,567 bytes (프로젝트 폴더).
- **GitHub**: Repo `endingx81/passbk` (public), 브랜치 main, HEAD 499cd2a, 태그 v1.1.2, 릴리즈 id 465920339 (에셋 2개).

## v1.1.3 — "NO PASSWORD" 유령 찾기 수정 + 해시 파일 오염 수정 (2026-12-02)
- **증상 (사용자 보고)**: v1.1.2를 설치했는데도 그대로. 스크린샷: 무차별 대입 라디오는 켜지고 옵션도 활성화됐는데, 찾기 결과가 "암호를 찾았습니다!" + "찾은 암호: NO PASSWORD", 시도 횟수 0개, 속도 0개/초, 경과 시간 0초. "이 암호로 압축 풀기"를 누르면 "압축 해제 실패 (종료 코드 2)".
- **진짜 원인 (확인됨 — 해시 파일 오염)**: `JohnCracker::RunCapture`가 stdout과 stderr를 **같은 파이프**에 연결 (`si.hStdOutput = hWrite; si.hStdError = hWrite;`). zip2john은 해시(stdout) 말고도 진단(stderr)을 출력하는데 ("ver 2.0 efh 5455 ... PKZIP Encr: ...", "If that is not the case, the hash may be uncrackable..."), 그 stderr 줄들이 해시 파일에 그대로 섞여 들어감. 실제 해시 파일(10줄): stderr 진단 6줄 + 진짜 해시 앞부분 + stderr 경고 2줄 + 해시 뒷부분 — 진짜 해시가 두 조각으로 갈라짐. 그래서 JtR이 진짜 해시를 못 읽고 0번 시도하고 즉시 종료, `--show`는 "NO PASSWORD"라는 유령 항목을 "찾음"으로 보고함.
- **"NO PASSWORD"의 정체**: JtR `--show`가 해시를 찾았는데 크랙된 암호가 없을 때 찍는 리터럴 플레이스홀더. PassBk 문자열이 아님. pot 파일에도 없음 (pot에는 하네스 "dragon" + 테스트 "abc"만 있었음). 즉 v1.1.2의 --show 파서가 이 플레이스홀더를 진짜 암호로 착각해서 "찾았다"고 한 것.
- **수정 1 (근본)**: `RunCapture`에서 stderr를 NUL로 돌림 (`CreateFileW(L"NUL", ...)` → `si.hStdError`), stdout만 캡처. 이제 해시 파일은 진짜 해시 1줄만 들어감 (223,416 bytes, stderr 흔적 없음). **주의**: `WorkerMain`의 john 실행부는 stderr를 stdout 파이프에 합치는 것을 **유지** — john의 실시간 진행 상황(guesses/c/s)이 stderr로 나오기 때문. 두 곳 다 `SetHandleInformation` + 같은 STARTUPINFO 패턴이라, 수정은 `RunCapture` 함수 기준으로 줄 단위로 정확히 타겟팅할 것 (문자열 치환은 두 곳 다 매칭돼서 실패함).
- **수정 2 (방어)**: `RefreshFoundPassword`에서 `pw == "NO PASSWORD"`면 스킵 (찾은 것으로 처리하지 않음).
- **검증 (PC에서 GUI 자동화 테스트)**: v1.1.3 빌드로 사용자의 `F:\downloads\downloads.zip`에 무차별 대입 실행 → 해시 파일 1줄(깨끗함), 5초 안에 "암호를 찾았습니다!" + 진짜 암호 표시, 7za로 6개 스크린샷 압축 해제 성공 (종료 코드 0). 사용자의 암호는 5자리 숫자 (pot에 기록됨 — 채팅에는 암호 값 노출 금지).
- **빌드**: PassBk.exe v1.1.3.0. Setup: `PassBkSetup.exe` 2,954,512 bytes + `PassBkSetup.zip` 2,710,426 bytes (프로젝트 폴더).
- **GitHub**: Repo `endingx81/passbk` (public), 브랜치 main, 태그 v1.1.3, 릴리즈 id (465937987) (에셋 2개).

## v1.1.4 — "현재 수준" 깨진 글자 수정 + JtR 세션 잠금 수정 (2026-12-02)
- **증상 (사용자 보고)**: "현재 수준" 필드에 깨진 글자가 나옴.
- **원인**: `CrackPasswordDlg::UpdateStatusUI`에서 UTF-8 `std::string`인 `levelText`를 `std::wstring(levelText.begin(), levelText.end())`로 바이트 단위 widening — UTF-8 바이트 하나하나가 wchar_t가 돼서 한글이 깨짐. 다른 라벨은 `L"..."` 리터럴이라 멀쩡했고 이것만 깨짐. 같은 잠재 버그가 `foundPassword`(찾은 암호), `currentTry`(지금 시도 중)에도 있었음.
- **수정**: `Utf8ToWide` 헬퍼 추가 (`MultiByteToWideChar(CP_UTF8)` 시도, 실패하면 CP_ACP 폴백) + 세 곳을 `Utf8ToWide(...)`로 교체. ASCII 전용(버전 태그, charset)은 그대로 둠.
- **같이 발견된 문제 — JtR 세션 잠금**: 테스트 중 찾기가 "John the Ripper가 비정상 종료되었습니다." + 0개 시도로 즉시 실패. 원인: 이전 john 세션이 남긴 `ezcrack.rec/.log`가 stale 상태로 남아 새 `--session=ezcrack` 실행이 "Crash recovery file is locked: ezcrack.rec"으로 실패. 직접 재현 확인 (john exit 1) → stale 파일 삭제 후 john이 정상 실행됨 (22M guesses/s) 확인.
- **수정**: `JohnCracker::Start()`에서 새 찾기 시작 전에 `ezcrack.rec`/`ezcrack.log` 삭제. `john.pot`(크랙된 암호 DB)은 건드리지 않음. 다이얼로그는 항상 Start()만 부르고 Resume()은 안 쓰므로 안전.
- **검증 (PC GUI 자동화 테스트)**: "현재 수준"이 "무차별 대입 1자리 (숫자+소문자)"로 깨끗하게 표시됨. 알려진 암호(5자리 숫자) 테스트 zip → 5초 안에 "암호를 찾았습니다!" + 정확한 암호 표시. 참고: 사용자의 `downloads.zip`은 파일이 추가돼 다시 압축된 상태라 기존 5자리 암호로는 안 찾아짐 — 암호가 바뀐 것으로 보이며 코드 문제는 아님.
- **빌드**: PassBk.exe v1.1.4.0. Setup: `PassBkSetup.exe` 2,957,069 bytes + `PassBkSetup.zip` 2,715,582 bytes (프로젝트 폴더).
- **GitHub**: Repo `endingx81/passbk` (public), 브랜치 main, HEAD 6c6f471, 태그 v1.1.4, 릴리즈 id 465967596 (에셋 2개).

## v1.1.5 — 현재 자리 실시간 표시 + 속도 파싱 수정 (2026-12-02)
- **증상 (사용자 보고)**: (1) "그래픽카드 이용한다고 안했어? 왜 CPU 사용율만 오르지?" (2) "현재 몇째 자리 검색 중인지 좀더 알려줘야지. 처음 설정한 사항 알려주는건데 무슨 소용이야" — "현재 수준"이 시작 설정("1자리부터")에서 안 바뀜.
- **원인 (자리 표시)**: `BuildLevelText`는 시도 횟수(`guesses`)로 현재 자리를 계산하는데, `guesses`는 JtR 실시간 상태 줄의 `<N>g`(크랙된 개수)에서 왔고 크랙 중에는 항상 0이라 자리가 1에서 안 움직임. 더 근본적으로 **JtR은 파이프로 실행하면 실행 중 상태 줄을 아예 출력하지 않음** (20초간 raw 바이트 확인: 시작 4줄만 나오고 이후 무음). 그래서 상태 파싱만으로는 실시간 진행을 알 수 없음.
- **수정 (자리 표시)**: 해시 형식별 속도 벤치마크(`john --test --format=PKZIP`, "Only one salt" 속도, 첫 실행 1회 ~6초, `%LOCALAPPDATA%\PassBk\John\rate_<format>.txt`에 캐시) + WorkerMain 루프에서 1초마다 `속도 x 경과 시간`으로 시도 횟수/현재 자리 재계산. `c/s` 파싱의 K/M/G 접미사("22053Kp/s")도 처리. 벤치마크 출력은 "22448K c/s"처럼 숫자와 c/s 사이에 공백이 있어 `ParseRateText`가 공백을 건너뛰게 수정 (처음엔 0을 반환해서 10M 기본값으로 떨어짐).
- **검증 (PC GUI 자동화 테스트)**: 8자리 테스트 zip으로 35초 실행 → "현재 수준"이 5자리 → 6자리로 바뀌고 시도 횟수가 59M → 553M으로 증가 (속도 ~19.8M/s, 벤치마크 캐시 `rate_PKZIP.txt` = 1.9782e+07). 첫 실행은 벤치마크 때문에 시작이 ~6초 늦어짐 (이후 캐시 사용으로 즉시 시작).
- **GPU 관련 (확인됨, 미구현)**: PC에 RTX 3090이 있고 JtR이 OpenCL 장치를 인식하지만, **JtR 1.9.1-ce에는 PKZIP(전통 ZipCrypto)용 GPU 포맷이 없음** (`ZIP-opencl`은 AES ZIP용 `$zip2$` 해시만 받고 `$pkzip$` 해시는 "No password hashes loaded"로 거부). 그래서 PKZIP은 CPU만 사용 가능하고 CPU 사용율이 오르는 게 정상. RAR/7z/AES-ZIP은 GPU 포맷(`rar-opencl`, `7z-opencl`, `ZIP-opencl`)이 있음. PKZIP GPU 경로는 hashcat(mode 17200) — 별도 도구 통합이 필요해 사용자 결정 대기.
- **빌드**: PassBk.exe v1.1.5.0. Setup: `PassBkSetup.exe` 3,130,514 bytes + `PassBkSetup.zip` 2,888,394 bytes (프로젝트 폴더).
- **GitHub**: Repo `endingx81/passbk` (public), 브랜치 main, HEAD 1c6d910, 태그 v1.1.5, 릴리즈 id 465985582 (에셋 2개).

## v1.2.0 — hashcat GPU 크래킹 (PKZIP) (2026-12-02)
- **배경 (사용자 요청)**: "그래픽카드 이용한다고 안했어? 왜 CPU 사용율만 오르지?" — JtR 1.9.1에는 PKZIP용 GPU 포맷이 없어서 CPU만 씀. 사용자가 hashcat GPU 통합을 승인.
- **방식**: hashcat 8.1.0을 첫 사용 때 GitHub(hashcat/hashcat)에서 받아 `%LOCALAPPDATA%\PassBk\Hashcat\hashcat-8.1.0\`에 전개 (~23MB → ~113MB). Setup에 안 넣음 (JtR과 같은 방식). PKZIP(`$pkzip$`) 해시만 hashcat GPU로, RAR/7z/AES-ZIP은 JtR CPU 유지.
- **해시 변환**: zip2john 출력은 `<파일>:$pkzip$...$/pkzip$:<내부>:<아카이브>::<경로>` 형태라 hashcat이 그대로는 안 받음. `CleanHashForHashcat`이 `$pkzip$...$/pkzip$` 부분만 잘라서 `%TEMP%\passbk_hashcat.hash`에 씀. `$pkzip$`를 `$pkzip2$`로 바꾸면 오히려 안 됨 (--identify가 거부). 모드는 `hashcat --identify`로 자동 결정 (17200/17210/17220/17225 중 첫 번째; 테스트 zip은 17210과 17225 둘 다 됨).
- **실행**: 무차별 대입은 `-a 3 -i --increment-min <min> --increment-max <max> -1 <charset> <mask>` (mask = `?1` x maxLen, `-1`은 문자셋 리터럴). 사전은 `-a 0`. `--status --status-timer=2 --session=passbk --potfile-disable --quiet`. hashcat은 JtR과 달리 실시간 상태(`Progress`/`Speed.#1`/`Status`)를 출력해서 시도 횟수·속도·현재 자리를 그대로 파싱 (추정 불필요).
- **속도 (RTX 3090, 실측)**: 벤치마크 모드 17200=11.58 GH/s, 17210=3.53 GH/s, 17225=21.38 GH/s. 실제 크래킹은 ~17.6 GH/s (17,755M개/초) — CPU JtR ~22M/s의 약 800배. 8자리 소문자 "abcdefgh"를 ~30초 만에 찾음 (CPU로는 수 시간). hashcat은 OpenCL로 RTX 3090을 씀 (CUDA Toolkit 미설치라 CUDA가 아니라 OpenCL 폴백 — 그래도 빠름).
- **주의**: hashcat 시작에 ~10-15초 걸림 (장치 감지 + 커널 컴파일) — 그 동안은 0개 시도/1자리부터로 보임. 첫 실행에만 hashcat 다운로드(~23MB) + JtR 벤치마크가 있으면 시작이 늦어짐.
- **빌드**: PassBk.exe v1.2.0.0 (517,120 bytes). Setup: `PassBkSetup.exe` 3,189,220 bytes + `PassBkSetup.zip` 2,947,112 bytes (프로젝트 폴더).
- **GitHub**: Repo `endingx81/passbk` (public), 브랜치 main, HEAD 1d35a4a, 태그 v1.2.0, 릴리즈 id 466012044 (에셋 2개).

## v1.2.1 — GPU 로딩 표시 (2026-12-02)
- **요청 (사용자)**: hashcat 시작 시 그래픽카드 데이터 로딩 중이라고 나오게 해달라고 함 (시작 후 ~10-15초간 0개 시도로 보여서 멈춘 것처럼 보임).
- **수정**: `CrackStatus`에 `statusText` 추가. hashcat 시작 시 "그래픽카드 데이터 로딩 중..."을 수준/상태 라벨에 표시하고, 첫 Progress 줄이 들어오면 "암호 탐색 중 (GPU)" + 실제 자리수로 전환. 대화상자 `UpdateStatusUI`가 `statusText`가 있을 때만 상태 라벨을 갱신 (JtR 경로는 기존 동작 유지).
- **검증 (PC GUI 자동화 테스트)**: 5초·10초 폴에서 "그래픽카드 데이터 로딩 중..." 표시, 15초 폴에서 "암호 탐색 중 (GPU)" + 7자리 + 40.27B 시도 + 17,805M개/초로 전환, 35초에 "abcdefgh" 찾음.
- **빌드**: PassBk.exe v1.2.1.0. Setup: `PassBkSetup.exe` 3,167,685 bytes + `PassBkSetup.zip` 2,924,326 bytes (프로젝트 폴더).
- **GitHub**: Repo `endingx81/passbk` (public), 브랜치 main, HEAD 43a74ca, 태그 v1.2.1, 릴리즈 id 466022245 (에셋 2개).

## v1.3.0 — 엑셀(.xlsx/.xls) 지원 (2026-12-02)
- **요청 (사용자)**: 엑셀 파일 여는 것도 추가해달라고 함.
- **방식**: Office 해시는 `office2john.py` (JtR run 디렉토리, .py 스크립트 — 컴파일된 exe 없음)로 추출하고, hashcat GPU로 풂. `office2john.py`는 Python이 필요해서 `FindPython()`으로 python/py를 찾음 (`SearchPathW`로 PATH 검색 + anaconda3/Python312/Python311 잘 알려진 경로; `RunCapture`는 private이라 익명 네임스페이스 헬퍼에서 못 부름 — 처음에 그걸로 빌드 에러 C2248 남).
- **해시**: office2john 출력은 `<파일>:$office$*...` 형태 — 파일명 접두사를 떼고 `$office$...` (agile, 2007+) 또는 `$oldoffice$...` (구형 .xls)만 해시 파일에 저장. hashcat은 깨끗한 해시가 필요하고 JtR도 깨끗한 형태를 받음.
- **GPU**: `HashcatRunner::IsOfficeHash`로 라우팅, `DetectMode`가 Office 모드 9500/9600/9700/9800도 받음 (`--identify`가 Office 2013 해시에 9600을 반환). 크랙된 줄은 `$office$*...:비밀번호` 형태 — 해시 안에 `:`가 없어서 마지막 `:` 뒤가 비밀번호. `CleanHashForHashcat`은 Office 해시를 그대로 복사.
- **속도 (RTX 3090, 실측)**: Office 2013 (agile, SHA512, 10만 회 반복) hashcat GPU ~26.4K개/초 — CPU JtR `office` 포맷 ~240개/초의 약 110배. PKZIP GPU(17.6 GH/s)보다 훨씬 느린 건 Office 암호화 자체가 반복 연산을 많이 해서 그럼 (설계상 느림). 5자리 숫자는 ~20초 만에 찾음. **주의**: 긴 비밀번호는 Office가 느려서 시간이 오래 걸림 (8자리 숫자+소문자는 GPU로도 수십 분~수 시간).
- **JtR 폴백**: hashcat이 없으면 JtR CPU `office`/`oldoffice` 포맷으로 풂. `FormatForHashFile`에 office/oldoffice 추가. `GetFormatRate`는 office 벤치마크가 "Raw: 5998 c/s real" 형태라 "Raw:" 줄도 파싱하게 함 (기존 "Only one salt:"/"Many salts:"가 없어서 10M 기본값으로 떨어지던 문제).
- **검증 (PC GUI 자동화 테스트)**: 암호 "12345"인 테스트 .xlsx (msoffcrypto-tool로 직접 만들어서 암호화, agile). 숫자만 체크하고 1-5자리 무차별 대입 → 5초·10초 폴에서 "그래픽카드 데이터 로딩 중...", 15초에 "암호 탐색 중 (GPU)" + 25.9K개/초, 20초에 "12345" 찾음. (처음 테스트는 숫자+소문자 36자라 5자리 공간이 6천만 개라 120초 안에 못 찾음 — 테스트만 숫자 전용으로 바꿔서 재확인. 프로그램 문제가 아님.)
- **빌드**: PassBk.exe v1.3.0.0. Setup: `PassBkSetup.exe` 3,172,627 bytes + `PassBkSetup.zip` 2,929,679 bytes (프로젝트 폴더).
- **GitHub**: Repo `endingx81/passbk` (public), 브랜치 main, HEAD a04d835, 태그 v1.3.0, 릴리즈 id 466052425 (에셋 2개).

## v1.3.1 — Python 없이 엑셀 해시 추출 (2026-12-02)
- **요청 (사용자)**: Python 필요 없는 버전으로 개선해달라고 함 (v1.3.0은 office2john.py 때문에 Python이 필요했음).
- **방식**: Office 해시 추출을 C++ 네이티브로 구현. 암호 걸린 Office 파일(.xlsx/.xls)은 OLE 복합 문서라서 Windows 내장 `StgOpenStorage` (ole32.lib, `#pragma comment(lib, "ole32.lib")`)로 `EncryptionInfo` 스트림을 직접 읽음 — Python도, office2john.py도, 직접 만든 CFB 파서도 필요 없음. office2john.py 소스를 읽고 해시 만드는 로직을 그대로 C++로 옮김.
- **Agile (Office 2010/2013, major 4 minor 4, flags 0x40)**: EncryptionInfo 8바이트 헤더 뒤의 XML에서 `<p:encryptedKey>` 속성을 문자열 검색으로 추출 (spinCount/keyBits/saltSize/hashAlgorithm/saltValue/encryptedVerifierHashInput/encryptedVerifierHashValue). SHA1→2010, SHA512→2013. base64 디코드 + hex 인코드해서 `$office$*버전*spin*keyBits*saltSize*saltHex*verifierInputHex*verifierHashHex[0:64]` 생성. 주의: `<keyData>`에도 saltValue가 있어서 encryptedKey 요소 기준으로 찾아야 함.
- **Office 2007 (CryptoAPI 바이너리 헤더)**: headerLength + 8개 4바이트 필드 + CSPName 뒤의 salt/verifier/verifierHash를 읽어서 `$office$*2007*verifierHashSize*keySize*saltSize*...` 생성.
- **구형 .xls (RC4, EncryptionInfo 스트림 없음)**: Workbook/Book 스트림에서 BIFF FILEPASS 레코드(0x2f)를 찾아서 단순 RC4 헤더(salt 16/verifier 16/hash 16)를 읽어 `$oldoffice$0*...` 생성. CryptoAPI RC4 변형은 네이티브 미지원 (office2john.py 경로가 없어져서 해당 파일은 실패 메시지가 나옴).
- **실수 기록**: 처음에 `FindPython`을 익명 네임스페이스 헬퍼로 만들었는데 `JohnCracker::RunCapture`가 private이라 C2248 빌드 에러 — `SearchPathW`로 바꿨다가, 네이티브 구현으로 갈아엎으면서 `FindPython` 자체를 삭제함. 두 번째로 pb_nopy2.py가 clean-block 문자열이 달라서 assert 실패로 파일 저장을 통째로 놓침 (part 1만 적용돼서 FindPython 미정의 빌드 에러) — 문자열이 안 맞으면 저장 전에 실패하니까, 긴 교체는 파일에서 실제 문자열을 먼저 읽고 할 것.
- **검증 (PC GUI 자동화 테스트)**: 암호 "12345"인 테스트 .xlsx, 숫자만 1-5자리 → 5초·10초 폴에서 "그래픽카드 데이터 로딩 중...", 15초에 "암호 탐색 중 (GPU)" + 26.3K개/초, 20초에 "12345" 찾음. office2john.py로 만든 해시와 동일한 결과 (크랙 성공이 곧 해시 정확성 증명).
- **빌드**: PassBk.exe v1.3.1.0. Setup: `PassBkSetup.exe` 3,295,031 bytes + `PassBkSetup.zip` 3,055,059 bytes (프로젝트 폴더; ole32 정적 링크라 v1.3.0보다 약간 큼).
- **GitHub**: Repo `endingx81/passbk` (public), 브랜치 main, HEAD 3743bac, 태그 v1.3.1, 릴리즈 id 466060470 (에셋 2개).

## v1.3.2 — 엑셀 보호 해제 (압축 풀기 방식) (2026-12-02)
- **요청 (사용자)**: "예전 엑셀파일은 압축 풀어서 암호를 그냥 없에는 방법도 있었는데 확인해줘" → 확인 결과 되는 방법이 맞고, 사용자가 "어"로 추가 승인.
- **방식**: .xlsx는 ZIP이라서 압축을 풀고 `xl/worksheets/sheet*.xml`의 `<sheetProtection .../>`와 `xl/workbook.xml`의 `<workbookProtection .../>`를 지우고 다시 넣으면 시트/통합문서 보호가 사라짐. 7za.exe로 원본 복사본(`<파일명>_보호해제.xlsx`)에 수정된 XML만 업데이트하는 방식이라 [Content_Types].xml 위치 등 나머지 ZIP 구조는 그대로 유지됨.
- **구현**: `JohnCracker::RemoveXlsxProtection` (JohnCracker.cpp) + `SevenZipHelper::UpdateFiles` (7za u, 작업 디렉토리를 temp로 해서 상대 경로 유지). 다이얼로그에 "엑셀 보호 해제" 버튼 (IDC_CRACK_BTN_UNPROTECT=7029, "업데이트 확인" 옆) — .xlsx 파일일 때만 활성화. 누르면 복사본을 만들고 보호 해제 개수(몇 개 항목)를 메시지로 표시. 보호가 없으면 "보호가 걸려 있지 않습니다". 암호화된 파일(열기 암호)은 압축 해제가 안 돼서 실패 메시지로 안내.
- **중요한 구분**: 이건 **편집 보호(시트/통합문서 보호) 해제**이지 **열기 암호(파일 암호화) 해제**가 아님. 열기 암호가 걸린 파일은 ZIP 자체가 암호화돼서 압축을 풀 수조차 없음 — 그건 크래킹이 필요. .xls(구형 바이너리)는 ZIP이 아니라서 이 방법이 안 통함 (버튼이 .xlsx일 때만 활성화).
- **검증 (PC GUI 자동화 테스트)**: 보호된 테스트 엑셀(시트+통합문서 보호, 암호 "secret") → 버튼 클릭 → `protected_보호해제.xlsx` 생성, sheet=False, workbook=False, 데이터(A1=Hello, A2=123) 그대로. 원본은 그대로 보호 유지. (주의: GUI 테스트 중 VM이 재시작돼서 테스트 프로세스가 끊겼지만, 출력 파일이 이미 만들어져 있었고 openpyxl로 직접 검증해서 PASS 확인. 끊긴 테스트의 PassBk.exe(PID 4492)는 taskkill로 정리.)
- **빌드**: PassBk.exe v1.3.2.0, 544,256 bytes. Setup: `PassBkSetup.exe` 3,304,170 bytes + `PassBkSetup.zip` 3,060,231 bytes (프로젝트 폴더).
- **GitHub**: Repo `endingx81/passbk` (public), 브랜치 main, HEAD 01806c4, 태그 v1.3.2, 릴리즈 id 466090005 (에셋 2개).

## v1.3.3 — 창 닫은 뒤 프로세스 잔존(좀비) 수정 (2026-12-02)
- **요청 (사용자)**: "pasbk가 한번 앱으로 열리고 닫으면, 다음은 백그라운드로 열리는데 화면에 아무것도 안나와서 사용할수가 없어".
- **원인**: 모달리스 다이얼로그를 주 창으로 쓰는 앱인데, 창을 닫아도 `GetMessageW`가 0을 반환하지 않아서 메시지 루프가 끝나지 않음. `Close()`가 `DestroyWindow`로 창을 없애고 `m_hDlg=NULL`로 만들지만, 그 뒤에 도착하는 메시지가 없어서 메인 스레드가 `GetMessageW`에서 영원히 블록됨 (스레드 상태 Wait/UserRequest로 확인). 프로세스가 백그라운드에 살아남아 싱글 인스턴스 뮤텍스(`PassBk_SingleInstance_2026`)를 계속 잡고 있음. 다음 실행은 뮤텍스를 보고 `FindWindowW`로 창을 찾는데 창은 이미 없어서 NULL → 조용히 종료. 그래서 사용자는 실행해도 아무 창도 못 봄. WM_NULL을 메인 스레드에 포스트하면 프로세스가 즉시 종료되는 것으로 루프 블록을 확정.
- **수정 1 (근본)**: `CrackPasswordDlg::Close()`에서 창 파괴 후 `PostQuitMessage(0)` 호출 → `GetMessageW`가 0을 반환하고 메인 루프가 빠져나가 프로세스 종료.
- **수정 2 (방어)**: `main.cpp` 싱글 인스턴스 분기 — 뮤텍스는 있는데 창이 없으면 1초 기다려 재시도하고, 그래도 창이 없으면 좀비로 간주하고 새 창을 그냥 띄움 (조용히 종료하면 사용자가 창을 전혀 못 봄). 뮤텍스 핸들은 유지해서 이 인스턴스가 살아있는 동안 다른 인스턴스가 중복 실행되지 않음.
- **검증 (PC GUI 자동화 테스트)**: (1) 실행→닫기→프로세스 종료 확인 PASS (이전엔 프로세스 잔존). (2) 다시 실행→창 뜸 PASS. (3) 구 빌드(v1.3.2) 좀비를 일부러 남기고 새 빌드 실행→창 뜸 PASS (좀비 PID와 새 PID 공존). (4) 싱글 인스턴스 bring-to-front PASS (두 번째 실행이 기존 창을 앞으로 가져오고 프로세스는 1개 유지 — `FindWindowW` 제목 인코딩 정상 확인).
- **빌드**: PassBk.exe v1.3.3.0, 543,744 bytes. Setup: `PassBkSetup.exe` 3,291,007 bytes + `PassBkSetup.zip` 3,047,077 bytes (프로젝트 폴더).
- **GitHub**: Repo `endingx81/passbk` (public), 브랜치 main, HEAD 70b8431.

## v1.3.4 — john 프로세스 고아(orphan) 수정 (2026-12-02)
- **요청 (사용자)**: "아까 프로그램이 꺼졌는데 john-avx2-omp.exe 이런 파일이 여러개 남아 계속 돌고 있었는데 니가 테스트 해서 남아있던건가?"
- **원인**: `john.exe`는 9,216바이트짜리 런처일 뿐이고, 실제 크래킹은 자식 프로세스 `john-avx2-omp.exe`(8MB)가 함. PassBk의 `Stop()`은 `TerminateProcess(m_johnProcess)`로 런처만 죽였고, 자식 john은 고아가 되어 계속 CPU를 쓰며 돌아감. 중지/닫기를 할 때마다 john이 하나씩 남음. Muse의 GUI 테스트(찾기를 시작하고 중지/종료한 횟수 많음)도 고아를 여럿 남긴 것이 맞고, 사용자가 직접 중지/닫기를 해도 똑같이 남는 PassBk 자체 버그였음.
- **수정**: john을 Windows Job Object에 넣음 (`CreateJobObjectW` + `AssignProcessToJobObject`, `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`). `Stop()`은 `TerminateJobObject`로 트리 전체(런처+자식)를 죽임. 워커 루프의 `m_stop` 분기도 잡을 종료. `KILL_ON_JOB_CLOSE`라서 PassBk가 강제 종료/크래시돼도 john이 같이 죽음 (고아 원천 차단).
- **검증 (PC GUI 자동화 테스트)**: 7z 테스트 파일로 JtR 경로 강제 (PKZIP은 hashcat GPU로 가서 john이 안 뜸 — 첫 테스트가 이 함정에 빠져 john 미관측 PASS가 됨). (1) 찾기 시작→john 뜸 확인→중지 클릭→john 사라짐 PASS. (2) 다시 찾기 시작→창 닫기→PassBk와 john 둘 다 사라짐 PASS.
- **빌드**: PassBk.exe v1.3.4.0, 544,768 bytes. Setup: `PassBkSetup.exe` 3,272,963 bytes + `PassBkSetup.zip` 3,026,084 bytes (프로젝트 폴더).
- **GitHub**: Repo `endingx81/passbk` (public), 브랜치 main, HEAD b9cafd6.

## v1.3.6 — PassBk 업데이트 버튼 + dist 패키징 (2026-12-05 배포, 2026-12-23 커밋)
- "PassBk 업데이트" 버튼 추가 (`AiOpenUpdater::CheckAndUpdateAsync(..., L"passbk", L"PassBk", L"1.3.6")`, IDC 7031).
- 설치 파일이 프로젝트 폴더 `PassBkSetup.exe` 방식에서 `dist\PassBk_v<버전>_Setup.exe/.zip` + `package_dist.ps1` 방식으로 바뀜 (위 "설치 파일" 항목).
- **빌드**: Setup 1,446,778 bytes + zip 1,221,253 bytes, programs 배포 완료. 코드가 미커밋 상태로 남아 있어 2026-12-23에 커밋 `fd446d7` + 태그 v1.3.6으로 기록함.

## v1.3.7 — EasyCrypt(.ezc) 암호 찾기 + 암호해제 (2026-12-23)
- **요청**: "easycrypt 암호찾기 기능을 passbk에 넣어달라고" (EasyZip v1.4.9에 .ezc 복호화가 들어간 직후).
- **방식**: .ezc 헤더(163B)의 솔트(@83, 16B)와 SHA-512(암호 CP_ACP+솔트)(@99, 64B)를 네이티브로 추출해 `$ezc$<sha512hex>:<salthex>` 해시 파일을 만들고, hashcat GPU 모드 1710(sha512($pass.$salt)) + `--hex-salt`로 탐색. 모드는 --identify에 맡기지 않고 1710으로 고정 (--identify는 1720/1730 등 같은 모양의 다른 모드도 나열함). 속도 실측 RTX 3090 약 1.47 GH/s (합성 해시 벤치마크).
- **암호해제 버튼**: 찾은 암호로 AES-256-CBC 복호화해 원본 파일 복원 (`JohnCracker::DecryptEzcFile`, EasyZip EzcEngine과 같은 포맷/무결성 검사: PKCS#7 패딩 + SHA-1 꼬리 + CRC 체크값). 출력은 `.ezc`만 벗긴 이름, 이미 있으면 `_암호해제`를 확장자 앞에 삽입해 기존 파일을 덮지 않음. 임시 파일에 복호화하고 검사 통과 후에만 이동.
- **한글 암호**: EasyCrypt는 암호를 CP949 바이트로 해시하므로, 사전 파일이 CP949 인코딩이어야 한글 암호가 맞는다 (UTF-8 사전의 한글 항목은 안 맞음). 찾은 암호는 hashcat이 맞힌 원본 바이트 그대로 복호화에 써서 인코딩 변환을 하지 않음.
- **같이 고친 기존 버그**: 따옴표 붙은 파일 경로 인자(`"report.txt.ezc"`, 드래그앤드롭/연결 프로그램)에서 뒤 따옴표가 경로에 남아 확장자 판정(.xlsx/.ezc)이 깨지던 main.cpp 인자 파싱 수정.
- **검증**: 콘솔 하네스 2종 전부 PASS — 합성 .ezc(숫자 무차별 대입, 콜론 든 암호 사전 탐색, 빈 파일, 5MB, 틀린 암호, 손상 파일, 기존 파일 비덮어쓰기) + 실제 EasyCrypt 2.4.8 샘플(영문/한글 암호, CP949 사전). GUI 자동화: .ezc로 열면 "EasyCrypt 암호해제" 버튼만 보이고, 무차별 대입→암호 찾음→버튼 활성화→클릭→원본 바이트 일치→창 닫으면 프로세스 종료까지 확인.
- **빌드**: PassBk.exe 614,400 bytes v1.3.7.0 (경고 0/오류 0). Setup `dist\PassBk_v1.3.7_Setup.exe` 1,456,110 bytes + zip 1,230,021 bytes. programs 수동 업로드 + 카드/versions.json 갱신 + 구버전 삭제, 라이브 200·크기·SHA-256 일치 확인.

## v1.3.8 — UTF-8 한글 사전 자동 인식·변환 (2026-12-23)
- **요청**: 한글 사전이 CP949여야 한다는 안내에 사용자가 "자동으로 인식할수있어? 한글파일인지? 형식이 틀리지?"라고 물음.
- **방식**: .ezc 사전 탐색 시작 시 사전 파일 앞 1MB를 샘플링해 엄격한 UTF-8 검증 + 한글 코드포인트 존재로 UTF-8 한글 사전을 판정 (CP949 한글 바이트는 거의 항상 UTF-8 검증에 실패하고, UTF-8 한글은 한글 코드포인트로 디코딩됨. ASCII는 양쪽 동일이라 변환 불필요). UTF-8 한글이면 전체 파일을 CP949 임시 사본(`%TEMP%\passbk_ezc_wordlist.txt`)으로 변환해 hashcat에 넘기고, 끝나면 삭제. CP949/ASCII 사전은 그대로 사용. 변환 불가 줄은 원본 유지.
- **검증**: 실제 EasyCrypt 한글 암호 샘플을 UTF-8 사전 / UTF-8 BOM 사전 / CP949 사전 세 가지로 전부 찾고 복호화 바이트 일치 확인.
- **빌드**: PassBk.exe 622,080 bytes v1.3.8.0. Setup `dist\PassBk_v1.3.8_Setup.exe` 1,460,095 bytes + zip 1,234,034 bytes. programs 수동 업로드(chmod 644 포함) + 카드/versions.json 갱신 + 구버전 삭제, 라이브 해시 일치 확인.

## v1.3.9 — PowerPoint(.pptx)/Word(.docx) 암호 찾기 (2026-12-23)
- **요청**: "ppt파일도 암호 걸수있나?" → "pptx랑 docx도 PassBk에 넣어줘".
- **방식**: pptx/docx는 엑셀과 같은 Office 암호화(MS-OFFCRYPTO Agile / ECMA-376 Standard)라 기존 네이티브 해시 추출(`ExtractOfficeHashNative`)과 복호화(`DecryptOfficeFile`)를 확장자만 넓혀 재사용. 결과 버튼은 파일 종류별로 "PPT 암호 해제"/"Word 암호 해제"/"엑셀 암호 해제"로 표시, 출력은 `<stem>_암호해제.pptx/.docx`. 엑셀 보호 해제 버튼은 .xlsx 전용 그대로.
- **검증**: msoffcrypto로 암호(12345) 건 pptx/docx 테스트 파일(평문 7.7KB — 4096바이트 이하 페이로드 OLE 손상 함정 회피) → 해시 추출 `$office$*201...` → 사전 탐색(GPU)으로 암호 찾음 → 복호화 바이트 일치, 틀린 암호 거부까지 전부 PASS. GUI: pptx로 열면 "PPT 암호 해제" 버튼만 표시 확인.
- **빌드**: PassBk.exe 623,616 bytes v1.3.9.0. Setup `dist\PassBk_v1.3.9_Setup.exe` 1,460,869 bytes + zip 1,234,747 bytes. programs 수동 업로드(chmod 644 포함) + 카드/versions.json 갱신 + 구버전 삭제, 라이브 해시 일치 확인.

## v1.3.11 — tailremote 패널 스타일 디자인 (2027-01-01)
- **요청**: 윈도우 프로그램 디자인을 tailremote 패널 스타일로 (흰 배경, 둥근 카드, 파란 주요 버튼, Segoe UI). 기능 동작 변경 없음.
- **방식**: 대화상자 452x412로 재배치, 그룹박스 제거하고 GDI+ 안티앨리어싱+0.5px 인셋 둥근 카드 3개(대상 파일/탐색 방식/진행 상황)를 부모가 그림. 버튼은 BS_OWNERDRAW(시작=파란 그라데이션 #2D75F0→#3A82F6, 결과 버튼=연파랑, 나머지=흰색+테두리, hover/pressed/disabled/포커스 링). Enter=시작은 DM_SETDEFID로 유지. 팔레트 본문 #181B21/보조 #707681/accent #347CF3/카드 테두리 #DDE1E8, 연보라 없음.
- **텍스트 박스 모서리 (사용자 지적 반영)**: 길이 입력칸은 부모가 그린 둥근 프레임 안에 가로 4DLU·세로 3DLU 패딩으로 인셋해 네모 Edit 창이 둥근 테두리를 덮지 않음. **함정: rc의 EDITTEXT 매크로는 WS_BORDER를 자동 추가해서 둥근 프레임 안에 네모 테두리가 또 보임** — 테두리 없는 `CONTROL "", id, "Edit", ...`로 바꿔야 함 (확대 캡처로 발견·수정). 사전 콤보박스는 네이티브 네모 모서리+윈도우 리전을 무시해서, 서브클래스 WM_PAINT 후 모서리를 카드 배경으로 덮고 둥근 테두리를 덧그림. 포커스 시 입력 프레임 accent 색.
- **검증**: 빌드 경고 0/오류 0, DesktopMCP 캡처(전체+입력칸 4배+콤보 3배 확대, 무차별 모드, 파일 인자 시 시작 버튼 활성), --register/--unregister 무음 종료 0, 창 닫으면 프로세스 종료 확인.

## 실수 기록
- (2026-12-02) EasyZip에 통합하는 방향으로 v1.5.0 코드를 다 짜고 빌드까지 성공(0 errors)했는데, 사용자가 분리 요청 — EasyZip 코드를 통째로 되돌려야 했다. **큰 기능은 통합 전에 분리 여부를 먼저 물을 것.**
- (2026-12-02) JohnCracker::RunCapture를 비정적 멤버로 두고 static인 ExtractHash에서 호출해 C2352 빌드 오류 — 정적 유틸은 static으로 선언할 것.
- (2026-12-02) .cpp를 두 번에 나눠 append하다 네임스페이스 닫는 `}`가 중복돼 brace 불일치 — append할 때는 앞부분 끝의 네임스페이스 닫힘 여부를 확인할 것.
- (2026-12-02) SevenZipHelper.cpp에서 `std::vector`를 쓰면서 `<vector>` include를 빼먹어 C2039 빌드 오류 — std::vector 쓰면 `<vector>` 포함할 것.
- (2026-12-02) SevenZipHelper는 7za.exe를 exe 옆에서 찾는데, 콘솔 테스트 하네스가 D:\tmp\에 있으면 못 찾아서 JtR 설치 실패 — 테스트할 땐 7za.exe를 하네스 옆에 복사할 것.
- (2026-12-02) SSH로 띄운 GUI 프로세스는 세션 0(Services)에 가면 창이 안 보이고 죽을 수 있음 — Console 세션 프로세스는 살아남음. GUI 동작 확인은 SSH tasklist/MainWindowTitle로 안 되고 사용자가 직접 화면에서 확인할 것.
- (2026-12-02) **john --show 출력 형식을 단정하지 말 것.** `--show`가 항상 `<name>:<password>:<uid>:...` (7필드)라고 가정하고 콜론 2개를 요구했는데, JtR 1.9.1-ce는 ZIP 해시를 `name:password` (콜론 1개)로 출력함. 찾아놓고도 "못 찾음"이 됨. 외부 도구 출력 형식은 실제 출력으로 확인하고, 두 가지 형식을 모두 처리할 것.
- (2026-12-02) **"no password"는 PassBk 문자열이 아니었다.** 소스 전수 grep에 없음 — JtR의 "No password hashes loaded"나 "암호를 찾지 못했습니다"를 사용자가 요약한 표현일 가능성이 큼. 사용자의 문구를 그대로 믿고 소스에서 찾지 말고, 실제 로그/pot 파일로 확인할 것 (john.pot에는 하네스 "dragon" 1건만 있었고 사용자 해시는 크랙된 적이 없었음).
- (2026-12-02) **GitHub API는 compact JSON을 반환한다** (`"tag_name":"v1.9.1-ce"` — 콜론 뒤 공백 없음). VM에서 `python json.load`로 본 예쁘게 출력된 JSON을 보고 `"tag_name": "` (공백 포함)으로 파싱했다가 CheckForUpdate가 실패함. JSON 파싱은 콜론 뒤 공백을 건너뛰고 따옴표를 찾을 것.
- (2026-12-02) JohnCracker.cpp에 이미 `TrimStr`이 있었는데 같은 익명 네임스페이스에 또 추가해서 C2084 중복 정의 — **새 헬퍼를 넣기 전에 같은 이름이 파일에 이미 있는지 grep으로 확인할 것**. (원본 TrimStr은 파일 뒤쪽에 있었고, 앞쪽에서 쓰는 코드는 앞쪽 정의를 써야 함 — 결국 원본을 앞쪽으로 옮기고 뒤쪽 것을 삭제하는 것으로 해결.)
- (2026-12-02) **RunCapture가 stdout+stderr를 같은 파이프에 합쳐서 해시 파일이 오염됐다.** zip2john의 stderr 진단이 해시 파일에 섞여 진짜 해시가 갈라지고, JtR이 0번 시도하고 "NO PASSWORD" 유령을 "찾음"으로 보고. 외부 도구의 stdout만 필요한 곳(해시 추출, --show 파싱)은 stderr를 분리/버릴 것. 단, john 실시간 진행 상황은 stderr로 나오니 WorkerMain의 합치기는 건드리면 안 됨.
- (2026-12-02) **"NO PASSWORD"를 진짜 암호로 착각했다.** JtR --show의 플레이스홀더 문자열인데, 파서가 콜론만 보고 암호로 받아들렸. 외부 도구 출력의 특수 문자열(플레이스홀더/요약)은 반드시 명시적으로 제외할 것.
- **(v1.1.4) UTF-8 `std::string`을 `std::wstring(s.begin(), s.end())`로 바이트 단위 widening 하면 한글이 깨진다.** "현재 수준"이 깨진 글자로 나온 원인. `MultiByteToWideChar(CP_UTF8)`로 변환할 것 (`Utf8ToWide` 헬퍼). ASCII 전용(버전 태그, charset)은 widening이 무해하지만 UTF-8이 섞일 수 있는 문자열(찾은 암호, 시도 중인 암호, 레벨 텍스트)은 반드시 변환할 것.
- **(v1.1.4) JtR 세션 파일(`ezcrack.rec`/`.log`)이 stale로 남으면 다음 찾기 실행이 "Crash recovery file is locked"으로 즉시 실패한다.** 이전 실행이 죽거나 끝난 뒤에도 세션 파일이 남아 있으면 `--session=ezcrack`이 exit 1로 실패하고 다이얼로그는 "비정상 종료" + 0개 시도를 보여준다. 새 찾기 시작(`Start()`) 전에 stale 세션 파일을 삭제할 것. `john.pot`은 건드리지 말 것 (크랙된 암호 DB).
- **(v1.1.5) JtR 실시간 상태 줄의 `<N>g`는 크랙된 개수이지 시도 횟수가 아니다.** 크랙 중에는 0이라 `BuildLevelText(guesses)`가 항상 1자리를 반환. 시도 횟수는 속도 x 경과 시간으로 구할 것.
- **(v1.1.5) JtR은 파이프로 실행하면 실행 중 상태 줄을 출력하지 않는다.** 20초간 raw 바이트를 읽어봐도 시작 4줄만 나오고 이후 무음. 실시간 진행 표시는 JtR 출력 파싱에 의존하면 안 되고, 벤치마크 속도 x 경과 시간으로 추정할 것. (`--status`도 .rec 파일이 체크포인트 때만 갱신돼서 stale함.)
- **(v1.1.5) 벤치마크 출력은 "22448K c/s"처럼 숫자와 c/s 사이에 공백이 있다.** `ParseRateText`가 공백을 안 건너뛰면 0을 반환해서 기본값(10M)으로 떨어짐. 속도 파싱은 공백을 건너뛰고 K/M/G 접미사를 처리할 것.
- **(v1.1.5) JtR 1.9.1-ce에는 PKZIP용 GPU 포맷이 없다.** `ZIP-opencl`은 AES ZIP(`$zip2$`)용이고 `$pkzip$` 해시는 안 받음. PKZIP GPU를 원하면 hashcat(mode 17200) 통합이 필요.
- **(v1.2.0) zip2john 해시 파일은 `$pkzip$`로 시작하지 않는다.** 파일명 접두사(`<파일>:$pkzip$...`)가 붙어 있어서 offset-0 prefix 검사는 항상 false를 반환하고 GPU 경로를 절대 안 탐. 해시 종류 판정은 첫 줄에 `$pkzip$`이 포함되는지로 할 것.
- **(v1.2.0) hashcat용 해시는 `$pkzip$`를 `$pkzip2$`로 바꾸면 안 된다.** `--identify`가 `$pkzip2$` 변환본을 거부하고 원래 `$pkzip$`만 받음. 파일명 접두사/꼬리 필드만 제거할 것.
- **(v1.2.0) hashcat 속도 파싱은 숫자와 단위 사이의 공백을 건너뛰어야 한다.** "238.7 MH/s"는 숫자와 "MH/s" 사이에 공백이 있어서 접미사 제거 후 바로 숫자를 찾으면 0을 반환. `ParseSpeedText`가 공백을 건너뛰게 수정 (JtR 벤치마크 `ParseRateText`와 같은 함정).
- **(v1.2.0) .rc 파일은 절대 ASCII로 읽고 쓰지 말 것.** `encoding="ascii", errors="ignore"`로 읽으면 UTF-8 한글(대화상자 제목 "암호 해제" 등)이 통째로 날아감 (36줄 손상). .rc 수정은 바이트 단위 replace로 할 것 (기존 규칙과 동일).

- **(v1.3.2) C++ 소스에서 문자열 끝에 백슬래시가 오면 두 개를 써야 한다.** `L"passbk_unprotect\\"`처럼 써야 하는데 JSON→heredoc→Python을 거치면서 백슬래시가 반으로 줄어들어 `L"passbk_unprotect\"`가 되었고, 닫는 따옴표가 이스케이프돼서 C2001 "newline in constant" 에러. 스크립트에서 C++ 경로 문자열을 만들 때는 백슬래시를 명시적으로 만들 것 (chr(92) 사용). (v1.3.2에서 passbk_unprotect, xl/workbook.xml, xl/worksheets 4곳을 전부 고침.)
- **(v1.3.2) CreateProcessW의 인자 순서를 헷갈리지 말 것.** lpEnvironment가 7번째, lpCurrentDirectory가 8번째. 작업 디렉토리를 7번째에 넣으면 C2664. 7za `u`를 temp 디렉토리 기준으로 실행하려면 lpCurrentDirectory(8번째)에 넣을 것.
- **(v1.3.2) 새 헬퍼를 넣기 전에 같은 이름이 파일에 이미 있는지 grep으로 확인할 것.** `ReadTextFile`/`WriteTextFile`을 새로 만들었는데 이미 같은 시그니처가 있어서 C2084 중복 정의. (v1.1.5의 TrimStr 실수와 같은 함정 — 이번엔 기존 헬퍼를 재사용하는 것으로 해결.)
- **(v1.3.2) `std::vector`를 쓰는 헤더는 `<vector>`를 포함할 것.** SevenZipHelper.h에 `UpdateFiles` 선언을 추가하면서 `<vector>` include를 빼먹어 C2039.
- **(v1.3.3) 모달리스 다이얼로그를 주 창으로 쓰는 앱은 창을 닫는다고 프로세스가 끝나지 않는다.** `DestroyWindow`로 창을 없애도 `GetMessageW`는 0을 반환하지 않아서 메시지 루프가 블록됨. 창 닫을 때 `PostQuitMessage(0)`를 명시적으로 호출할 것. (v1.1.1에서 싱글 인스턴스 뮤텍스를 넣을 때 이걸 안 해서, 닫은 뒤 좀비 프로세스가 뮤텍스를 잡고 다음 실행을 조용히 막는 버그가 v1.3.2까지 살아남음.)
- **(v1.3.3) 싱글 인스턴스 분기는 "뮤텍스 있음 + 창 없음"을 조용히 종료로 처리하면 안 된다.** 그 조합은 좀비 프로세스(창은 없고 뮤텍스만 잡음)인데, 조용히 종료하면 사용자는 창을 전혀 못 봄. 재시도 후에도 창이 없으면 좀비로 간주하고 새 창을 띄울 것.
- **(v1.3.3) 프로세스가 안 죽는 원인은 스레드 상태로 확인할 것.** 메인 스레드 Wait/UserRequest + CPU 거의 0 = `GetMessageW` 블록. 조인 대기가 아니라 메시지 루프 문제였음. WM_NULL을 메인 스레드에 포스트해서 프로세스가 끝나면 루프 블록 확정.
- **(v1.3.3) 소스 파일의 줄바꿈을 확인하고 앵커를 맞출 것.** main.cpp는 LF 전용, CrackPasswordDlg.cpp는 LF 위주 혼합이라 `\r\n` 앵커가 안 맞음. 바이트 단위로 실제 줄바꿈을 확인한 뒤 스크립트를 쓸 것. (Close()의 `if (m_hDlg)`는 8칸 들여쓰기라 4칸 앵커도 안 맞았음.)
- **(v1.3.4) `john.exe`는 런처다.** 9KB짜리 래퍼가 CPU에 맞는 실제 바이너리(`john-avx2-omp.exe`, 8MB)를 자식으로 띄움. `TerminateProcess`로 런처만 죽이면 자식이 고아가 되어 계속 돎. 자식을 띄우는 외부 도구는 Job Object로 트리째 관리할 것 (`TerminateJobObject` + `KILL_ON_JOB_CLOSE`).
- **(v1.3.4) 고아 프로세스는 Stop/닫기 테스트에서 자식 프로세스까지 확인할 것.** PassBk가 사라졌다고 끝이 아니라 `john-avx2-omp.exe`가 tasklist에 남는지까지 봐야 함.
- **(v1.3.4) PKZIP 테스트는 hashcat GPU 경로로 간다.** john 고아 테스트를 PKZIP 파일로 하면 john이 아예 안 떠서 "중지 후 john 없음"이 가짜 PASS가 됨. JtR 경로를 강제하려면 RAR/7z 파일로 테스트할 것.
- **(v1.3.5) BCrypt 해시 호출은 호출마다 해시 객체를 만들고 부순다.** Agile 키 유도 100,000번 반복을 BCryptHashData로 돌리면 ~300초 걸림. 키 유도(SHA1/SHA256/SHA384/SHA512)는 순수 C++ SHA로 하고, BCrypt는 AES(호출 횟수 적음)에만 쓸 것. 손수 짠 SHA는 FIPS 180-4 테스트 벡터로 전부 검증할 것.
- **(v1.3.5) uint64_t를 64비트 이상 시프트하면 미정의 동작이다.** SHA-512 패딩 길이 루프 `bits >> (8*i)` (i=15..0)는 시프트량이 64를 넘으면 마스크돼서 바이트가 중복됨. SHA512("")는 bits==0이라 우연히 통과. 길이 상위 8바이트는 0으로 명시적으로 쓸 것.
- **(v1.3.5) msoffcrypto의 OLE writer는 작은 파일을 망가뜨린다.** 암호화된 페이로드가 4096바이트 이하면 EncryptedPackage를 미니 스트림에 쓰는데, 일반 섹터 인덱스를 미니 섹터 인덱스로 써서 EncryptionInfo 데이터를 덮어씀. msoffcrypto로 만든 테스트 xlsx는 페이로드가 4096바이트를 넘게(평문 ~5KB 이상) 만들 것. 작은 파일이 복호화 안 되면 PassBk 버그가 아니라 테스트 파일이 깨진 것 — msoffcrypto 자체도 자기 출력을 못 읽음.
- **(v1.3.5) IStream::Stat 크기가 실제 스트림보다 클 수 있다.** 디렉토리 크기(1864)대로 한 번에 Read하면 STG_E_READFAULT(0x80030109). 512바이트씩 나눠 읽으면 실제 길이(1472)까지만 읽히고 다음 Read에서 실패. Stat 크기를 맹신하지 말고 청크 단위로 읽을 것.
- **(v1.3.5) Python raw 문자열(r'...')의 \uXXXX는 유니코드 이스케이프가 아니다.** `r'D:\tmp\test_\uc554...'`는 백슬래시+u+숫자 그대로라서 `os.path.exists`가 항상 False. 한글 경로는 일반 문자열에 실제 한글을 쓸 것.
- **(v1.3.5) 세션 0에서는 IsWindowVisible()이 모든 창에 False를 반환한다.** 다이얼로그 자체도 안 보이는 것으로 나옴. 표시 여부는 WS_VISIBLE 스타일 비트(`GetWindowLongW(hwnd, GWL_STYLE) & 0x10000000`)로 확인할 것.
- **(v1.3.5) 모달 MessageBox를 띄우는 버튼 핸들러에는 SendMessageW(BM_CLICK)를 쓰면 안 된다.** 테스트 스크립트가 MessageBox가 닫히길 기다리면서 데드락(437초). 그런 클릭은 PostMessageW로 보낼 것.
- **(v1.3.5) .xlsx 암호 해제는 Agile + Office 2007 Standard만 지원한다.** 구형 .xls(RC4)는 OLE 구조가 달라서 지원 안 함. `DecryptOfficeFile`은 .xlsx만 받고 .xls는 명확한 오류 메시지를 반환할 것.
- **(v1.3.7) hashcat은 구분자(:)가 든 암호를 `$HEX[<hex>]`로 인코딩해 출력한다.** "p@ss:word"가 `$HEX[704073733a776f7264]`로 나와서, 그대로 복호화에 쓰면 암호 불일치가 됨 (하네스 테스트에서 발견). 찾은 암호 파싱은 `$HEX[...]`를 원본 바이트로 디코딩할 것. 비인쇄 바이트(한글 CP949 등)도 같은 인코딩으로 나온다.
- **(v1.3.7) 따옴표 경로 인자는 앞 따옴표만 지우면 뒤 따옴표가 남는다.** main.cpp가 `find_first_not_of(" \t\"")`로 앞 따옴표를 지운 뒤 `front()=='"'` 검사를 해서, `"파일.ezc"`가 `파일.ezc"`가 되고 확장자 판정이 전부 깨졌다 (GUI 테스트에서 발견). 따옴표 인자는 닫는 따옴표까지 제대로 파싱할 것.
- **(v1.3.7) 수동 scp 업로드 파일은 chmod 644를 안 하면 라이브 다운로드가 index.html로 폴백된다.** VM 경유 파일은 600 권한이라 Caddy가 못 읽는데, try_files 폴백 때문에 HTTP 200 + HTML이 내려가서 "200 확인"만으로는 통과로 보인다. 라이브 검증은 Content-Type/크기/해시까지 대조할 것. (같은 날 올린 EasyZip v1.4.9도 같은 상태였어서 같이 고침.)

## 공통 규칙: 설치 완료 전 프로그램 실행 금지 (2026-12-31 사용자 지시)
- 설치 프로그램(Setup)은 설치가 완전히 끝난 뒤에만 프로그램을 실행한다. 파일 복사·바로가기·시작프로그램 등록·제거 정보 등록이 끝나기 전에 프로그램 창(설정 창 포함)이 뜨면 안 된다.
- 실행은 설치 완료 화면의 "프로그램 실행" 체크박스(기본 체크)를 켠 상태로 완료 버튼을 눌렀을 때만 한다.
- 업데이트 설치 경로도 같다: 설치가 완전히 끝난 뒤에만 프로그램을 재실행한다.
- 단일 인스턴스 앱은 설치 중 실행되면 설정 창을 띄울 수 있으므로, 설치 중 앱을 실행해 검증/등록하는 방식은 금지한다. 검증은 --selftest 같은 창 없는 모드로 한다.
- 이 규칙은 모든 프로그램 공통이다. (EasyCapture v1.0.0에서 설치 완료 전에 프로그램 창이 먼저 떠서 사용자가 지적함 — 반복되는 문제라 공통사항으로 기록)
- **easyinstall의 `--register`/`--unregister` 자동 호출은 기본 꺼짐(opt-in)이다 (2026-12-31 사용자 결정, easyinstall v1.0.12).** 파일 연결·셸 메뉴 등록이 필요한 프로그램만 패키징 시 `package_dist.ps1 -Register`(또는 easyinstall CLI `--register 1`, GUI 체크박스)로 켠다. opt-in 현황: clearMax·easypic·easyzip(파일 연결/셸 메뉴), easycapture(시작프로그램 경로 갱신/해제), easyplayer(--unregister 파일 연결 정리). 나머지는 호출하지 않는다. 그래도 프로그램 진입부에서 `--register`/`--unregister`를 창 없이 처리하는 무음 처리는 방어선으로 유지한다.

## v1.4.0 (2027-01-01) Office/ODF 형식 확장
- 사용자 지시: "office라고 하니까 별거 없어보이자나, 최대한 늘려야지". 부제목 "Office"를 "Office 문서 (doc·xls·ppt·docx·xlsx·pptx) · ODF (odt·ods·odp)"로 구체화.
- 구형 OLE: doc(WordDocument FIB+table stream), xls(FILEPASS), ppt(Current User->UserEditAtom->PersistDirectory->CryptSession10Container 0x2F14, 실패 시 헤더 스캔 폴백) 해시 추출 추가. simple RC4+MD5 $oldoffice$0/$1(hashcat 9700), RC4 CryptoAPI+SHA1 $3/$4(9800), 56비트 $5는 hashcat 모드 없음 -> John oldoffice로 라우팅(IsOfficeHash가 $5 제외). XOR 난독화는 크랙 가능한 해시가 없어 명확히 오류 표시.
- OOXML: docm/xlsm/pptm/xlsb 확장자 추가(암호화 구조 동일), hashcat 9400(2007) 모드 화이트리스트 누락 수정.
- ODF odt/ods/odp: manifest.xml encryption-data에서 $odf$ 해시 추출(libreoffice2john 방식), AES-256(hashcat 18400)/Blowfish(18600) GPU, John odf 폴백. 암호 해제 파일 만들기는 ODF 1.2 AES만(SHA256 시작키+PBKDF2-HMAC-SHA1+AES-CBC, 체크섬 검증, encryption-data 제거 후 7za update). Blowfish는 암호 찾기만, 해제 파일은 미지원 안내. 구형 doc/xls/ppt도 해제 파일 없이 찾은 암호로 원본 열기 안내.
- 검증(D:\tmp\passbk-test140): msoffcrypto 실샘플 doc/xls/ppt CryptoAPI, docx/xlsx Agile+2007, 생성 pptx, 합성 OLE simple RC4 doc/xls + 56비트 doc, 생성 ODF AES odt/ods/odp + Blowfish odt. 해시 추출 전부 성공, hashcat 사전 크랙 전부 성공(9700/9800/9400/9600/18400/18600), 56비트는 John oldoffice, Blowfish는 John odf도 성공. ODF AES 해제 파일 content.xml 평문+encryption-data 제거 확인, 잘못된 암호 거부. XOR xls는 XOR 미지원 오류 확인. UI 캡처로 부제목 잘림 없음 확인.
- 주의: 해시 추출 스플라이스 시 마커가 주석 내부 문자열과 겹쳐 헬퍼가 삭제된 사고 있었음(git HEAD에서 복원 후 재적용). 마커는 코드 줄 전체로 잡을 것.
- Setup 1,483,180 bytes SHA256 bc197bce..., zip 1,256,039 bytes e757885b.... programs 수동 업로드, 구버전 삭제, chmod 644, 라이브 200/해시/카드 확인. 설치는 사용자 몫.

## v1.4.1 (2027-01-01) ODF 실파일 규격 수정
- v1.4.0 ODF 합성 샘플이 실제 규격과 달랐음: 실제 ODF 항목은 raw-DEFLATE 압축 후 암호화, 체크섬은 압축 스트림 첫 1024바이트, AES는 PKCS#7 패딩. v1.4.0 해제 파일 만들기는 실파일에서 실패했을 것.
- 수정: PKCS#7 언패딩+체크섬(압축 스트림)+자체 InflateRaw(RFC1951) 후 manifest:size 검증. 해시 추출은 AES 암호문 1040바이트 이상 항목 선택(content.xml 우선), 미만이면 작은 문서 오류 안내. Blowfish 알고리즘명 urn 변형 허용. 최신 LibreOffice Argon2id+AES-GCM(wholesome, encrypted-package)과 OpenPGP 암호화는 미지원으로 명확히 안내(hashcat/John 모드 없음).
- 검증: deflate-후-암호화 규격으로 샘플 재생성, 추출+hashcat 18400/18600 크랙+AES 해제 전부 성공, 전체 형식 크랙 재확인.
- Setup 1,488,897 bytes SHA256 1d08ad2a..., zip 1,261,686 bytes 3a78be4a.... programs 교체, 라이브 200/해시 확인.


## v1.4.2 (2027-01-01) 업데이트 버튼 하나로 통합
- 사용자 지적: "pass bk 업데이트 버튼이 왜 2개야?" — JtR 행의 "업데이트 확인"(John the Ripper)과 하단 "PassBk 업데이트"(앱 자체)가 이름이 비슷해 중복으로 보였다. 작동 테스트를 안 한 게 아니라 두 기능이 따로 있었던 것.
- 수정: 버튼을 하단 "업데이트 확인" 하나로 통합. 누르면 JtR 최신 버전을 먼저 확인하고(업데이트 시작 시에만 앱 확인 생략), 이어서 PassBk 자체 업데이트(versions.json)를 확인한다. JtR 버전 표시는 그대로 유지하고 라벨 폭을 넓혔다.
- 교훈: 대상이 다른 버튼은 이름에 대상을 넣거나 하나로 합쳐서, 사용자가 중복으로 오해하지 않게 할 것. 배포 전 실제 클릭 경로(버튼→조회→판정 표시)를 테스트할 것.
- 검증: 새 빌드 실행 캡처에서 업데이트 버튼 1개(UIA count=1), 실제 클릭 시 상태 문구 "John the Ripper는 이미 최신 버전입니다 (v1.9.1-ce)" 후 "PassBk은(는) 이미 최신 버전(v1.4.2)입니다" 다이얼로그까지 확인. Setup 1,489,055 bytes SHA256 c21c2944..., zip 1,261,918 bytes 40711966.... programs 수동 업로드, 구버전 삭제, chmod 644, 라이브 200/해시/카드/TailRemote 카드 유지 확인. 설치는 사용자 몫.

## v1.4.3 (2027-01-01) clearMax v1.46 디자인 기준 적용
- 사용자 확정 기준(clearMax v1.46)으로 UI만 변경, 기능·레이아웃·클릭 영역 유지: 흰 배경, 본문 #1F2937, 보조 #6B7280, 섹션 제목(탐색 방식/진행 상황) 작은 회색, 네모 모서리 반경 0(카드·버튼·입력칸·콤보·진행바), 그림자 제거, 흰 카드+옅은 테두리 #E5E7EB, 주요 버튼(시작) 파랑 #2563EB 단색, 일반 버튼 흰색+옅은 테두리(호버 #F4F5F7), 체크박스·라디오 파랑(네이티브), 대상 파일/찾은 암호 입력칸 흰색, 콤보박스·진행바 트랙·비활성 버튼 #F4F5F7. 아이콘 유지, 연보라 없음.
- 콤보박스는 네이티브 닫힌 상태가 WM_CTLCOLOR를 무시하고 흰색으로 그려져서, 서브클래스 WM_PAINT에서 #F4F5F7 배경+선택 텍스트+셰브론+네모 테두리로 다시 그림(호버 #E9EBEF, 포커스 파란 테두리+포커스 사각형). 기하·클릭 영역은 네이티브 그대로.
- 길이 입력칸 숫자가 프레임 중심보다 2.5px 위에 있어 입력칸을 1DLU 내림(RC y 205→206). 확대 캡처 실측 숫자 중심 424.0 vs 프레임 중심 424.5.
- 검증: MSBuild Release x64 경고/오류 없이 빌드(PassBk.exe 682,496 bytes), DesktopMCP로 격리 복사본(D:\tmp\passbk-v143-test) 실행 캡처 — 메인/무차별 모드/콤보 호버·드롭다운/버튼 호버/호버 해제/입력칸·체크박스·콤보 확대/최소화→복원(복원 전후 픽셀 차이 없음). 픽셀 샘플링으로 배경 #FFFFFF, 테두리 #E5E7EB, 보조 #6B7280, 본문 #1F2937, 콤보·진행바 #F4F5F7, 시작 버튼 #2563EB 확인. --register/--unregister 무음 종료 0 확인.
- 패키징 opt-in 현황 유지: PassBk는 -Register 없이 패키징(호출 없음), 진입부 무음 처리는 방어선으로 유지. 설치 완료 전 창 없음.
- Setup `dist\PassBk_v1.4.3_Setup.exe` 1,499,366 bytes SHA256 37576ef3..., zip 1,268,354 bytes 09981292.... programs 수동 병합 업로드(deploy_programs.ps1 미사용, 업로드 직전 최신 index/versions 재읽어 PassBk 항목만 교체·다른 14개 항목 보존), 구버전 v1.4.2 서버 파일 삭제, chmod 644, 라이브 200·크기·SHA-256·카드 v1.4.3 확인. 설치·실기 확인은 사용자 몫.

## v1.4.4 체크박스 체크 글리프 교체 (2027-01-02)
- 네이티브 체크박스 4개(숫자·소문자·대문자·기호)에 파란 채움 + 흰색 Segoe MDL2 Assets 체크 글리프 U+E73E(중앙·ClearType) 커스텀 페인트 적용. 중간 상태 U+E73C, 라디오 원 점은 네이티브 그대로, 더블 버퍼링, 기능·레이아웃·클릭 영역 무변경.
- 검증: Release x64 빌드(PassBk.exe 684,544 bytes), 격리 복사본 실앱 캡처(사전/무차별 모드)+확대본으로 활성·비활성 체크 모양 직접 확인. 패키징 opt-in 아님(-Register 없음), PassBk.exe+7za.exe 스테이징. Setup 1,500,856 bytes SHA256 ed5107e8..., zip 1,269,365 bytes 32c9bb45.... programs 배포(최신 index/versions 병합, 수동 파일 보존, 구버전 삭제, chmod 644, 라이브 200·크기·해시 확인). 설치·실기 확인은 사용자 몫.
