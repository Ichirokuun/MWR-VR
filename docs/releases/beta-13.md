## MWR VR — Beta 13

Unofficial VR mod for the *Call of Duty: Modern Warfare Remastered* campaign, based on [Overlord](https://github.com/Aeka0/Overlord) by Aeka0.

> **Test build.** Expect crashes and rough edges.

### Changes since Beta 12 Hotfix 1

**Full body**

- **Full-body IK:** you now see your torso and legs, with crouch, prone/crawl and jump poses.
- **Full body** toggle (Launcher › Personalization › Body). Turn it off for the arms-only view. On by default.
- **Body item display:** show stowed items as real models, simple icons, or nothing, with or without the full body.
- **Redrawn icons** for the knife, grenades, claymore, pistol, flare and magazine.
- **Magazine marker:** an icon marks the magazine position on the side opposite the pistol holster.

**Rendering**

- **Upscaling:** AMD FSR 1.0 (any GPU) and NVIDIA DLSS (RTX GPUs), with render scale and sharpness settings.
- **DLSS 5 neural rendering** option. It needs `nvngx_dlssnr.dll` in the game folder, which is **not** included.

**Cutscenes and weapons**

- **Scripted cameras:** improved head tracking in linked cutscenes across the campaign.
- **Grip pulls the magazine** (optional): use the off-hand Grip instead of the Trigger. Off by default.
- Launcher and executable now display **Beta 13** (file version **0.1.0.14**).

### Downloads

| File | Use |
| --- | --- |
| `MWR-VR-Beta-13-Setup.exe` | One-click installer (recommended) |
| `MWR-VR-Beta-13.zip` | Manual install: extract next to `h1_sp64_ship.exe` |
| `MWR-VR-Beta-13-source.zip` | Source snapshot with dependencies (GPLv3). The NVIDIA DLSS SDK is not included; place it in `../ext/dlss` to build. |

### Validation and known issues

- Checked only with a simulated headset. **Full body, items, upscaling and cutscenes still need real-headset checks.**
- With Full body on, the holstered pistol can be hidden inside the hip and chest items can be partly covered.
- The smoke, claymore and flare icons were not observed in game.
- Earlier Beta 12 known issues still apply; see the [Beta 12 notes](https://github.com/lesan0622/MWR-VR/releases/tag/v0.1-beta12).

### Reporting problems

Email **lesan00622@gmail.com**, attaching the ZIP made by **Ctrl+Shift+F8** in-game while the problem is occurring.

---

## MWR VR — Beta 13 (한국어)

> **시험판입니다.** 충돌이나 미완성 기능이 있을 수 있습니다.

### Beta 12 Hotfix 1 이후 변경 사항

**전신**

- **전신 IK:** 몸통과 다리가 보이며, 앉기·엎드리기(기기)·점프 자세를 지원합니다.
- **전신 표시** 설정(런처 › 개인 설정 › 신체). 끄면 팔만 보입니다. 기본 켜짐.
- **아이템 표시:** 장착 아이템을 실제 모델, 단순한 아이콘, 표시 안 함 중에서 고릅니다. 전신 표시를 꺼도 적용됩니다.
- **아이콘 새로 그림:** 칼, 수류탄류, 클레이모어, 권총, 조명탄, 탄창.
- **탄창 위치 표시:** 권총집 반대쪽에 탄창 아이콘이 나옵니다.

**렌더링**

- **업스케일링:** AMD FSR 1.0(모든 GPU), NVIDIA DLSS(RTX GPU). 렌더 해상도와 선명도를 조절합니다.
- **DLSS 5 뉴럴 렌더링** 옵션. 게임 폴더에 `nvngx_dlssnr.dll`이 필요하며, 이 파일은 **포함되어 있지 않습니다**.

**컷신과 무기**

- **연출 카메라:** 캠페인 전반의 링크형 컷신에서 고개 추적을 개선했습니다.
- **Grip으로 탄창 빼기**(선택): Trigger 대신 보조손 Grip을 씁니다. 기본 꺼짐.
- 런처와 실행 파일 표기를 **Beta 13**, 파일 버전을 **0.1.0.14**로 변경했습니다.

### 다운로드

| 파일 | 용도 |
| --- | --- |
| `MWR-VR-Beta-13-Setup.exe` | 원클릭 설치 (권장) |
| `MWR-VR-Beta-13.zip` | 수동 설치: `h1_sp64_ship.exe`가 있는 폴더에 풀기 |
| `MWR-VR-Beta-13-source.zip` | 외부 라이브러리를 포함한 소스 스냅샷 (GPLv3). NVIDIA DLSS SDK는 포함되지 않으며, 빌드하려면 `../ext/dlss`에 넣어야 합니다. |

### 검증과 알려진 문제

- 모의 헤드셋으로만 확인했습니다. **전신, 아이템, 업스케일링, 컷신은 실제 헤드셋 확인이 필요합니다.**
- 전신 표시를 켜면 권총집의 권총이 엉덩이에 묻히거나 가슴 아이템이 일부 가려질 수 있습니다.
- 연막탄·클레이모어·조명탄 아이콘은 게임 안에서 확인하지 못했습니다.
- Beta 12의 알려진 문제는 그대로 적용됩니다. [Beta 12 노트](https://github.com/lesan0622/MWR-VR/releases/tag/v0.1-beta12)를 참고하세요.

### 문제 보고

**lesan00622@gmail.com**으로 보내 주세요. 문제가 발생한 상태에서 **Ctrl+Shift+F8**을 눌러 생성된 진단 ZIP을 첨부해 주세요.
