## MWR VR — Beta 13

Unofficial VR mod for the *Call of Duty: Modern Warfare Remastered* campaign, based on [Overlord](https://github.com/Aeka0/Overlord) by Aeka0.

> **Test build.** Expect crashes and rough edges.

### Changes since Beta 12 Hotfix 1

**Full body and body items**

- **Full-body IK:** you now see your torso and legs, with walk/run, crouch, staged prone and crawl, and jump animations.
- **Full body** toggle (Launcher › Personalization › Body). Turn it off for the arms-only view. On by default.
- **Body item display:** show stowed items as real models, simple icons, or nothing, with or without the full body.
- **Redrawn icons** for the knife, grenades, claymore, pistol, flare and magazine.
- **Magazine marker:** an icon marks the magazine position on the side opposite the pistol holster.
- **Height and arms:** height calibration falls back to your T-pose arm span when the floor height is clearly wrong, and the arm scale no longer goes below 100%.
- **Physical crouch and prone** no longer lower the view twice.

**Rendering**

- **Upscaling:** AMD FSR 1.0 (any GPU) and NVIDIA DLSS (RTX GPUs), with render scale and sharpness settings.
- **DLSS 5 neural rendering** option with a strength slider, switchable in game. It needs `nvngx_dlssnr.dll` in the game folder, which is **not** included.

**Weapons and interaction**

- **Grenade pin with your teeth:** hold Trigger with the pin at your mouth, then pull the grenade away.
- **Grip pulls the magazine** (optional): use the off-hand Grip instead of the Trigger. Off by default.
- **Game ammo display:** "Always show ammo" now uses the game's own ammo UI at the gun.
- **Trigger finger discipline:** the index finger now rests along the trigger guard until you touch the trigger.
- **Grip fit:** adjusted the AK-47 rear grip height and the support grips for the AK grenade launcher and M4 grenadier.
- **M203:** an upright front hand (gunstock) can now take the support grip, and an empty launcher stays closed.
- **Scopes** no longer go blank when automatic ADS is off.
- **Air support designator** (*War Pig*, Heat): the paint action now registers with the mission script.
- **C4 detonator** (Heat): no longer stays stuck in your hand once C4 is put away.
- **Pistol magazine** held in your hand follows the wrist more closely.
- **Barrett:** fixed invisible arms during the sniper segment.
- **Invisible stowed guns:** fixed the M4A1 and other belt or multi-part magazine guns not showing when stowed.

**Cutscenes, death and missions**

- **Scripted cameras:** cutscenes that lock you to a moving rig now follow the authored camera, with free head look on top.
- **Death:** the view now sinks to the ground with the fall instead of staying at standing height, and the death quote is visible.
- **Mounted guns and seats:** raised the view on Heat's ground minigun; seated positions now face the centre of their aiming arc.
- **Training (*F.N.G.*):** more VR actions (sprint, aim, stance, melee, grenades, weapon swap) now advance the prompts, and the knife works on the targets.
- Launcher and executable now display **Beta 13** (file version **0.1.0.14**).

### Downloads

| File | Use |
| --- | --- |
| `MWR-VR-Beta-13-Setup.exe` | One-click installer (recommended) |
| `MWR-VR-Beta-13.zip` | Manual install: extract next to `h1_sp64_ship.exe` |
| `MWR-VR-Beta-13-source.zip` | Source snapshot with dependencies (GPLv3). The NVIDIA DLSS SDK is not included; place it in `../ext/dlss` to build. |

### Validation and known issues

- Checked only with a simulated headset. **Most changes above still need real-headset checks.**
- With Full body on, the holstered pistol can be hidden inside the hip and chest items can be partly covered.
- The smoke, claymore and flare icons were not observed in game.
- The helicopter boarding camera on the cargo ship mission may still not behave as intended.
- Earlier Beta 12 known issues still apply; see the [Beta 12 notes](https://github.com/lesan0622/MWR-VR/releases/tag/v0.1-beta12).

### Reporting problems

Email **lesan00622@gmail.com**, attaching the ZIP made by **Ctrl+Shift+F8** in-game while the problem is occurring.

---

## MWR VR — Beta 13 (한국어)

> **시험판입니다.** 충돌이나 미완성 기능이 있을 수 있습니다.

### Beta 12 Hotfix 1 이후 변경 사항

**전신과 신체 아이템**

- **전신 IK:** 몸통과 다리가 보이며, 걷기·달리기, 앉기, 단계적 엎드리기와 기기, 점프 동작을 지원합니다.
- **전신 표시** 설정(런처 › 개인 설정 › 신체). 끄면 팔만 보입니다. 기본 켜짐.
- **아이템 표시:** 장착 아이템을 실제 모델, 단순한 아이콘, 표시 안 함 중에서 고릅니다. 전신 표시를 꺼도 적용됩니다.
- **아이콘 새로 그림:** 칼, 수류탄류, 클레이모어, 권총, 조명탄, 탄창.
- **탄창 위치 표시:** 권총집 반대쪽에 탄창 아이콘이 나옵니다.
- **키와 팔 길이:** 바닥 높이가 크게 어긋나면 T자 자세의 팔 길이로 키를 측정하며, 팔 배율은 100% 아래로 내려가지 않습니다.
- **실제로 앉거나 엎드릴 때** 시야가 두 번 내려가던 문제를 수정했습니다.

**렌더링**

- **업스케일링:** AMD FSR 1.0(모든 GPU), NVIDIA DLSS(RTX GPU). 렌더 해상도와 선명도를 조절합니다.
- **DLSS 5 뉴럴 렌더링** 옵션과 강도 조절. 게임 중에도 켜고 끌 수 있습니다. 게임 폴더에 `nvngx_dlssnr.dll`이 필요하며, 이 파일은 **포함되어 있지 않습니다**.

**무기와 상호작용**

- **이빨로 수류탄 핀 뽑기:** 핀을 입에 대고 Trigger를 누른 채 수류탄을 당깁니다.
- **Grip으로 탄창 빼기**(선택): Trigger 대신 보조손 Grip을 씁니다. 기본 꺼짐.
- **게임 탄약 표시:** "탄약 항상 표시"는 이제 게임 원본 탄약 UI를 총 옆에 표시합니다.
- **방아쇠 손가락:** 방아쇠에 손을 대기 전에는 검지가 방아쇠울 옆에 놓입니다.
- **파지 위치:** AK-47 뒷손잡이 높이와, AK 유탄발사기·M4 유탄발사기의 보조손 파지를 조정했습니다.
- **M203:** 앞손을 세워 잡아도(건스톡) 보조 파지가 되며, 탄이 없으면 발사관이 열리지 않습니다.
- **스코프:** 자동 ADS를 꺼도 화면이 비지 않습니다.
- **공습 유도 장치**(*War Pig*, Heat): 지점 지정이 미션 스크립트에 인식됩니다.
- **C4 격발기**(Heat): C4를 집어넣은 뒤에도 손에 남던 문제를 수정했습니다.
- **손에 든 권총 탄창**이 손목을 더 잘 따라갑니다.
- **Barrett:** 저격 구간에서 팔이 보이지 않던 문제를 수정했습니다.
- **수납한 총이 안 보이던 문제:** M4A1 등 탄띠식이거나 탄창이 분리된 모델의 총을 수납해도 보이게 했습니다.

**컷신, 사망, 미션**

- **연출 카메라:** 움직이는 장치에 플레이어가 고정되는 컷신에서 원래 연출 카메라를 따르며, 고개는 자유롭게 돌릴 수 있습니다.
- **사망:** 선 높이에 머물지 않고 쓰러지듯 시야가 바닥으로 내려가며, 사망 문구가 보입니다.
- **거치 무기와 좌석:** Heat 지상 미니건의 시야 높이를 올렸고, 좌석에서는 조준 범위의 중앙을 바라봅니다.
- **훈련소(*F.N.G.*):** 전력 질주, 조준, 자세, 근접 공격, 수류탄, 무기 교체 같은 VR 동작이 안내를 더 잘 진행시키며, 표적에 칼이 먹힙니다.
- 런처와 실행 파일 표기를 **Beta 13**, 파일 버전을 **0.1.0.14**로 변경했습니다.

### 다운로드

| 파일 | 용도 |
| --- | --- |
| `MWR-VR-Beta-13-Setup.exe` | 원클릭 설치 (권장) |
| `MWR-VR-Beta-13.zip` | 수동 설치: `h1_sp64_ship.exe`가 있는 폴더에 풀기 |
| `MWR-VR-Beta-13-source.zip` | 외부 라이브러리를 포함한 소스 스냅샷 (GPLv3). NVIDIA DLSS SDK는 포함되지 않으며, 빌드하려면 `../ext/dlss`에 넣어야 합니다. |

### 검증과 알려진 문제

- 모의 헤드셋으로만 확인했습니다. **위 변경 사항 대부분은 실제 헤드셋 확인이 필요합니다.**
- 전신 표시를 켜면 권총집의 권총이 엉덩이에 묻히거나 가슴 아이템이 일부 가려질 수 있습니다.
- 연막탄·클레이모어·조명탄 아이콘은 게임 안에서 확인하지 못했습니다.
- 화물선 미션에서 헬기에 탈 때 카메라가 의도대로 동작하지 않을 수 있습니다.
- Beta 12의 알려진 문제는 그대로 적용됩니다. [Beta 12 노트](https://github.com/lesan0622/MWR-VR/releases/tag/v0.1-beta12)를 참고하세요.

### 문제 보고

**lesan00622@gmail.com**으로 보내 주세요. 문제가 발생한 상태에서 **Ctrl+Shift+F8**을 눌러 생성된 진단 ZIP을 첨부해 주세요.
