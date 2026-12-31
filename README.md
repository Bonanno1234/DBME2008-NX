# Dragon Ball Z Mugen Edition 2008 (DBME2008-NX) - Nintendo Switch Port

![Platform](https://img.shields.io/badge/Platform-Nintendo%20Switch-E60012?style=flat-square)
![Version](https://img.shields.io/badge/Release-v1.4.6-blue?style=flat-square)
![Status](https://img.shields.io/badge/Status-Playable-brightgreen?style=flat-square)
![License](https://img.shields.io/badge/License-MIT-lightgrey?style=flat-square)

**Language / Ngôn ngữ:** [English](#english) | [Tiếng Việt](#tieng-viet)

---

<a id="english"></a>
# English

An unofficial native port of **Dragon Ball Z Mugen Edition 2008** (WinMUGEN) to **Nintendo Switch**, built via C++17 static x86 recompilation paired with a custom SDL2 / libnx / Win32-Allegro HLE runtime (no Ikemen GO or emulator).

> **Disclaimer:** This repository contains only the port source code, HLE runtime, recompiler tooling, and documentation. **No copyrighted game assets, original executables (`DBME2008.exe`), sprites, stages, or audio files are included.** You must provide your own copy of the original game data files to play.

## Gameplay Video & Screenshots

<!-- Replace YOUR_YOUTUBE_VIDEO_ID with your YouTube video ID (the code after v= or youtu.be/). If HD thumbnail shows gray, change maxresdefault.jpg to hqdefault.jpg -->
<p align="center">
  <a href="https://www.youtube.com/watch?v=QFCwBefAe_o" target="_blank">
    <img src="https://img.youtube.com/vi/QFCwBefAe_o/maxresdefault.jpg" alt="DBME2008-NX Nintendo Switch Gameplay" width="720" />
  </a>
</p>
<p align="center">
  <a href="https://www.youtube.com/watch?v=QFCwBefAe_o" target="_blank">
    <img src="https://img.shields.io/badge/Watch%20Gameplay%20on-YouTube-FF0000?style=for-the-badge&logo=youtube&logoColor=white" alt="Watch on YouTube" />
  </a>
</p>

<!-- Replace with actual screenshots captured directly from Nintendo Switch hardware -->
| Main Menu | In-Game |
| :---: | :---: |
| <img width="1280" height="720" alt="2026123116010900" src="https://github.com/user-attachments/assets/c8c6d35e-eca5-42a6-8462-2e79b64a078d" />| <img width="1280" height="720" alt="2026123116014700" src="https://github.com/user-attachments/assets/12987fa0-6833-43a4-aadc-4859431847b6" /> |

## Features

- **Native Static Recompilation & HLE Runtime:** Compiled natively to AArch64 (`devkitA64` / C++17) with custom Win32, DirectX/Allegro 4, and MP3/OGG (`dr_mp3`, `stb_vorbis`) BGM HLE layers.
- **Full Controller & Local 2-Player Support:** Supports Handheld, Pro Controller, Dual Joy-Con, and horizontal **Single Joy-Con** 2P play with hot-plug deduplication, independent P1/P2 Left Stick + D-Pad diagonal assist, and automatic `SL`/`SR` remapping on Single Joy-Con.
- **In-Game Switch Overlay (`R3` / Single Joy-Con Stick-Click):**
  - `1. MOVE COMMAND`: Live auto-detected movelist for both P1 & P2 mapped directly to Switch buttons.
  - `2. CONTROLS`: On-screen controller & Easy Skill reference.
  - `3. SETTINGS`: Screen scaling, Easy Skill toggle, **Fix Freeze** (round reset via `F4` pulse), and **Fix Move Command** (live guest heap scan to re-detect P1 & P2 fighters).
- **Fullscreen Scaling & Persistent Settings:** Runs at 720p Handheld / 1080p Docked with persistent SD card configuration.

## Requirements & Installation

### Requirements

- A modded Nintendo Switch running custom firmware (tested on **Atmosphere [e.g., 1.8.0]** / **HOS [e.g., 19.0.1]**)
- Original **Dragon Ball Z Mugen Edition 2008** PC game data folders (`chars/`, `data/`, `font/`, `sound/`, `stages/`)

### Installation Steps

1. Download the latest release archive (`DBME2008-NX.nro`) from the [Releases](../../releases) page.
2. Extract the archive to the root of your SD card so the folder structure looks like this:

   ```text
   sdmc:/switch/DBME2008-NX/
   |-- DBME2008-NX.nro
   |-- chars/         <-- Copy your original game folders here
   |-- data/
   |-- font/
   |-- sound/
   `-- stages/
   ```

3. Copy the required folders (`chars/`, `data/`, `font/`, `sound/`, `stages/`) from your PC copy of **Dragon Ball Z Mugen Edition 2008** into `sdmc:/switch/DBME2008-NX/`.
4. Launch via **Homebrew Menu** using **Title Override / Full RAM mode** (hold `R` while launching any installed game; Applet Mode is not supported due to RAM limits).

## How to Play & Controls

### Full Controller (Handheld / Pro Controller / Dual Joy-Con)

| Action | Switch Input (P1 & P2) |
| :--- | :--- |
| Move / Jump / Crouch / Block | Left Stick / D-Pad (Hold Back to block) |
| Light / Medium / Heavy Punch (`x` / `y` / `z`) | `B` / `A` / `L` |
| Light / Medium / Heavy Kick (`a` / `b` / `c`) | `Y` / `X` / `R` |
| Start / Confirm | `+` (Plus) |
| Back / Pause / Escape | `-` (Minus) |
| Toggle In-Game Overlay (P1) | Press Right Stick (`R3`) |

### Horizontal Single Joy-Con (2-Player Tabletop)

| Action | Single Joy-Con Input |
| :--- | :--- |
| Move / Navigate | Analog Stick |
| Light / Medium Punch (`x` / `y`) | Bottom / Right Face Button |
| Light / Medium Kick (`a` / `b`) | Left / Top Face Button |
| Heavy Punch / Heavy Kick (`z` / `c`) | `SL` / `SR` |
| Start / Pause | `+` or `-` |
| Toggle In-Game Overlay (P1) | Press Analog Stick |

### Easy Skill Shortcuts (Full Controllers — P1 & P2)

When **Easy Skill** is enabled in Overlay Tab `3. SETTINGS`, both P1 and P2 can fire quarter-circle specials and supers without complex D-Pad motions:

| Shortcut | Executed MUGEN Input | Typical Move |
| :--- | :--- | :--- |
| Hold `ZR` + `Y` / `X` / `B` / `A` | `↓↘→` + `a` / `b` / `x` / `y` | Forward Special Attacks / Ki Blasts |
| Hold `ZR` + `L` / `R` | `↓↘→ ↓↘→` + `z` / `c` | Super / Ultimate Attacks |
| Hold `ZL` + `Y` / `X` / `B` | `↓↙←` + `a` / `b` / `x` | Back Special Attacks / Counters |
| Hold `ZL` + `A` / `R` / `L` | `a+b` / `b+c` / `a+b+c` | Multi-button Charge / Transform / Burst |

### Using the In-Game Overlay

- Press **`R3`** (or **Stick-Click** on P1 Single Joy-Con) anytime during a match to open the Switch Overlay.
- Switch tabs using **`L` / `R`** (or **`X`** on Single Joy-Con); press **`B`** or **`R3`** to resume.
- **Check Moves:** Open `1. MOVE COMMAND` to see live Switch button combos for both active fighters.
- **Unstuck a Frozen Match:** If a custom character freezes mid-animation, open `3. SETTINGS` and select **`FIX FREEZE (RESET ROUND / UNSTUCK FIGHTERS)`** to reset the round cleanly without restarting the app.
- **Refresh Move List:** If `1. MOVE COMMAND` ever appears empty after a stage transition, open `3. SETTINGS` and select **`FIX MOVE COMMAND (AUTO-DETECT P1 & P2 NOW)`**.

## How to Select Hidden Characters

If you are playing with the **Enhanced 96-Character Roster** (`11×11` select grid with 8 visible rows + **3 hidden rows**):

1. On the **Character Select** screen, move your cursor down to the **bottom visible row (Row 8)**.
2. **Keep pressing Down (`↓`)** — the cursor will scroll below the visible frame into **Hidden Rows 9, 10, and 11**!
3. **Quick Shortcut:** Because grid wrapping is enabled, you can also press **Up (`↑`)** from the very top row (Row 1) to jump straight to the bottom hidden row (Row 11).
4. Watch the character portrait and name preview on the side as you move across the hidden rows, then press **`A` / `B`** (or any attack button) to confirm your pick.

> **Hidden Roster Highlights:** Includes Dragon Ball Super & movie fighters (Ultra Instinct Goku, Ultra Ego Vegeta, Beast Gohan, Orange Piccolo, Gogeta Blue, Vegito Blue, Golden Frieza, Jiren, Beerus, Goku Black, Merged Zamasu, Hit, Broly SSJ4, Tapion, Turles, Cooler, Janemba, Bojack) plus bonus crossover fighters (Jotaro, Kenshiro, Kenshin, Negan, Constantine, Spawn, Scorpion, Naruto, Guts, CJ, Kamen Rider Decade, Freddy, Jason).

## Testing Status

This port was tested on real Nintendo Switch hardware before release. Below is the exact scope verified for **v1.4.6**:

- **Test Hardware:** [e.g., Nintendo Switch OLED / V1]
- **System / CFW:** [e.g., HOS 19.0.1 / Atmosphere 1.8.0]
- **Playtest Coverage:** Core arcade/versus matches, local 2-player Dual & Single Joy-Con sessions, in-game Overlay (Move Command, Settings, Fix Freeze), and audio playback across stages.

| Component | Status | Notes |
| :--- | :---: | :--- |
| Boot & Main Menus | Verified | Launches cleanly in Full RAM mode |
| Core Gameplay & Controls | Verified | Full controller + Single Joy-Con `SL`/`SR` verified |
| Local 2-Player Multiplayer | Verified | Independent P1/P2 inputs, Analog Stick, and hot-plug |
| In-Game Overlay & Recovery Tools | Verified | Move Command auto-detection, Fix Freeze, Fix Move Cmd |
| Performance (Handheld / Docked) | Verified | Stable 60 FPS during standard matches |
| Audio & Stage BGM | Verified | MP3/OGG playback and sound effects verified |
| Save / Config Persistence | Verified | Settings persist across relaunches on SD card |
| Sleep Mode & Wake | Partial | Basic wake works; extended sleep tests welcome |
| All Custom / Third-Party Chars | Partial | WinMUGEN SFFv1 only; SFFv2 (MUGEN 1.1) chars unsupported |

## Known Issues

- **[Limitation]** **Applet Mode is not supported** — launching from Album will run out of RAM and crash; always use Title Override (hold `R` on a game).
- **[Limitation]** Only **WinMUGEN (`SFFv1`)** characters and stages are supported; MUGEN 1.0/1.1 `SFFv2` assets will not load.
- **[Minor]** Some third-party MUGEN characters with custom helper/state bugs may occasionally lock up mid-match — open the Overlay and run **Fix Freeze** to reset the round without restarting the app.
- **[Minor]** On stages with rapid BGM transitions, if the Move Command tab appears blank, run **Fix Move Command** in Overlay Tab `3. SETTINGS` to re-scan active fighters immediately.

## How to Report a Bug

This port is actively maintained. If you run into a crash, softlock, audio/visual glitch, or controller issue, please open a [GitHub Issue](../../issues/new/choose) using the **Bug Report** template and provide:

1. **Port Version:** (e.g., `v1.4.6`)
2. **Console & Firmware:** (e.g., Switch V1/OLED, HOS version, Atmosphere version)
3. **Launch Method:** Full RAM (Title Override) or Applet Mode
4. **Source of Game Files:** Original DBME2008 PC pack (or note if custom characters/stages were added)
5. **Steps to Reproduce:** What happened right before the bug occurred (character, stage, controller mode, action)
6. **Crash Log / Media:** Attach the log from `sdmc:/atmosphere/crash_reports/` (if it crashed) or a short photo/video if it is a visual glitch.

> Issues without firmware details or reproduction steps may take longer to investigate.

## Changelog

### v1.4.6 - 2026-12-31

- **Single Joy-Con `SL`/`SR` & Overlay Fix:** Mapped devkitPro SDL2 Single Joy-Con `TRIGGERLEFT`/`TRIGGERRIGHT` (`SL`/`SR`) directly to Heavy Punch (`z`) and Heavy Kick (`c`), disabled Easy Skill hijack on Single Joy-Con, and bound P1 Stick-Click to toggle the in-game Overlay.
- **In-Game Recovery Tools (v1.4.5):** Added **Fix Freeze** (`F4` round-reset pulse) and **Fix Move Command** (live WinMUGEN guest heap scan + 12s stage-load BGM anti-wipe guard) in Overlay Tab 3.
- **Symmetric 2-Player Input Overhaul (v1.4.4):** Verified all 11 P2 Allegro scancodes from `DBME2008.exe` (`0x4B5978`) against `data/mugen.cfg`, refactored input handling to symmetric `PlayerInput g_players[2]` with independent Analog Stick, D-Pad diagonal assist, Easy Skill macros, and controller hot-plug deduplication.
- **Audio & Stability (v1.2–v1.4.2):** Fixed Move Command wipe on stage BGM loads in `bgm_player.cpp` and resolved audio/scaling issues on Switch hardware.

## Credits & Acknowledgements

- **Original Game:** Dragon Ball Z Mugen Edition 2008 (WinMUGEN community edition; M.U.G.E.N engine by Elecbyte)
- **Port Author:** Bonano
- **Tools & Libraries:** devkitPro (`devkitA64`), `libnx`, `SDL2`, `dr_mp3`, `stb_vorbis`, and upstream open-source contributors

---

<a id="tieng-viet"></a>
# Tiếng Việt

Bản port native không chính thức của **Dragon Ball Z Mugen Edition 2008** (WinMUGEN) lên **Nintendo Switch**, được xây dựng bằng kỹ thuật tái biên dịch tĩnh x86 sang C++17 (AArch64) kết hợp lớp HLE runtime SDL2 / libnx / Win32-Allegro (không dùng Ikemen GO hay giả lập).

> **Lưu ý bản quyền:** Kho mã nguồn này chỉ chứa mã nguồn bản port, lớp HLE runtime, công cụ recompiler và tài liệu hướng dẫn. **Không bao gồm tệp thực thi gốc (`DBME2008.exe`), hình ảnh, màn chơi hay âm thanh có bản quyền.** Bạn cần tự chép thư mục dữ liệu từ bản PC gốc để chơi.

## Video Gameplay

<!-- Thay YOUR_YOUTUBE_VIDEO_ID bằng mã video YouTube của bạn (đoạn sau v= hoặc youtu.be/). Nếu ảnh bìa HD hiện khung xám, đổi maxresdefault.jpg thành hqdefault.jpg -->
<p align="center">
  <a href="https://www.youtube.com/watch?v=QFCwBefAe_o" target="_blank">
    <img src="https://img.youtube.com/vi/QFCwBefAe_o/maxresdefault.jpg" alt="DBME2008-NX Nintendo Switch Gameplay" width="720" />
  </a>
</p>
<p align="center">
  <a href="https://www.youtube.com/watch?v=QFCwBefAe_o" target="_blank">
    <img src="https://img.shields.io/badge/Xem%20Gameplay%20tr%C3%AAn-YouTube-FF0000?style=for-the-badge&logo=youtube&logoColor=white" alt="Xem trên YouTube" />
  </a>
</p>

## Tính năng nổi bật

- **Chạy Native tốc độ 60 FPS:** Biên dịch trực tiếp sang AArch64 (`devkitA64` / C++17), tích hợp bộ giải mã nhạc nền MP3/OGG (`dr_mp3`, `stb_vorbis`).
- **Hỗ trợ đầy đủ tay cầm & Chơi 2 người (2P):** Tương thích Handheld, Pro Controller, 2 Joy-Con ghép đôi và **tách ngang 2 Joy-Con đơn** chơi 2 người (tự nhận diện `SL`/`SR` làm nút đánh nặng `L`/`R`, hỗ trợ cần analog độc lập cho cả P1 & P2, tự chống trùng tay khi tháo/lắp).
- **Menu Overlay trong game (`R3` hoặc nhấn Cần Analog trên Joy-Con đơn P1):**
  - `1. MOVE COMMAND`: Tự nhận diện nhân vật P1 & P2 đang đánh và hiển thị bảng chiêu thức quy đổi thẳng sang nút Switch.
  - `2. CONTROLS`: Bảng tra cứu nhanh nút bấm và tổ hợp Easy Skill.
  - `3. SETTINGS`: Chỉnh tỷ lệ màn hình, bật/tắt Easy Skill, **Fix Freeze** (reset hiệp khi nhân vật bị đơ/kẹt hoạt cảnh) và **Fix Move Command** (quét lại RAM để hiện bảng chiêu ngay lập tức nếu bị trống).

## Yêu cầu & Cài đặt

1. Máy Nintendo Switch đã hack chạy CFW (khuyến nghị **Atmosphere** mới nhất).
2. Tải gói phát hành `DBME2008-NX.nro` tại mục [Releases](../../releases) và giải nén vào gốc thẻ nhớ SD theo cấu trúc:

   ```text
   sdmc:/switch/DBME2008-NX/
   |-- DBME2008-NX.nro
   |-- chars/         <-- Chép dữ liệu từ bản PC vào đây
   |-- data/
   |-- font/
   |-- sound/
   `-- stages/
   ```

3. Chép đủ 5 thư mục (`chars/`, `data/`, `font/`, `sound/`, `stages/`) từ bản PC vào `sdmc:/switch/DBME2008-NX/`.
4. Mở qua **Homebrew Menu** ở chế độ **Full RAM (Title Override)** bằng cách **giữ nút `R` khi mở một game bất kỳ** (không chạy qua Album / Applet Mode vì thiếu RAM sẽ crash).

## Hướng dẫn cách chơi & Điều khiển

### Tay cầm đầy đủ (Handheld / Pro Controller / 2 Joy-Con ghép đôi)

| Thao tác | Nút bấm trên Switch (P1 & P2) |
| :--- | :--- |
| Di chuyển / Nhảy / Ngồi / Đỡ đòn | Cần Analog trái / Phím D-Pad (Giữ lùi để đỡ) |
| Đấm Nhẹ / Vừa / Mạnh (`x` / `y` / `z`) | `B` / `A` / `L` |
| Đá Nhẹ / Vừa / Mạnh (`a` / `b` / `c`) | `Y` / `X` / `R` |
| Start / Xác nhận | `+` (Plus) |
| Quay lại / Tạm dừng (Pause) | `-` (Minus) |
| Mở / Đóng Menu Overlay (P1) | Nhấn cần Analog phải (`R3`) |

### Chơi 2 người bằng 2 Joy-Con đơn cầm ngang

| Thao tác | Nút bấm trên Joy-Con đơn |
| :--- | :--- |
| Di chuyển / Chọn menu | Cần Analog |
| Đấm Nhẹ / Đấm Vừa (`x` / `y`) | Nút dưới / Nút phải |
| Đá Nhẹ / Đá Vừa (`a` / `b`) | Nút trái / Nút trên |
| Đấm Mạnh / Đá Mạnh (`z` / `c`) | `SL` / `SR` |
| Start / Tạm dừng | `+` hoặc `-` |
| Mở / Đóng Menu Overlay (P1) | Nhấn xuống cần Analog |

### Tung chiêu nhanh — Easy Skill (Dành cho tay cầm đầy đủ P1 & P2)

Khi bật **Easy Skill** trong mục `3. SETTINGS`, cả P1 và P2 có thể ra chiêu chưởng/tuyệt kỹ cực dễ mà không cần miết D-Pad phức tạp:

| Tổ hợp bấm nhanh | Lệnh MUGEN thực thi | Loại chiêu thường gặp |
| :--- | :--- | :--- |
| Giữ `ZR` + `Y` / `X` / `B` / `A` | `↓↘→` + `a` / `b` / `x` / `y` | Chiêu chưởng tiến / Đòn đặc biệt |
| Giữ `ZR` + `L` / `R` | `↓↘→ ↓↘→` + `z` / `c` | Tuyệt kỹ / Siêu chưởng (Super / Ultimate) |
| Giữ `ZL` + `Y` / `X` / `B` | `↓↙←` + `a` / `b` / `x` | Chiêu lùi / Phản đòn / Dịch chuyển |
| Giữ `ZL` + `A` / `R` / `L` | `a+b` / `b+c` / `a+b+c` | Gồng Ki / Biến hình / Đòn tổ hợp nhiều nút |

### Cách dùng Menu Overlay trong trận đấu

- Bấm **`R3`** (hoặc **nhấn cần Analog** nếu P1 dùng Joy-Con đơn) bất kỳ lúc nào trong trận để mở Overlay.
- Chuyển tab bằng **`L` / `R`** (hoặc nút **`X`** trên Joy-Con đơn); bấm **`B`** hoặc **`R3`** để quay lại trận.
- **Xem bảng chiêu thức:** Mở tab `1. MOVE COMMAND` để xem chiêu của cả P1 và P2 đã đổi sẵn sang ký hiệu nút Switch.
- **Gỡ lỗi nhân vật bị đơ:** Nếu một nhân vật ngoài bị kẹt hoạt cảnh đứng im, mở tab `3. SETTINGS` → chọn **`FIX FREEZE (RESET ROUND / UNSTUCK FIGHTERS)`** để reset lại hiệp ngay lập tức mà không cần thoát game.
- **Sửa lỗi trống bảng chiêu:** Nếu vào màn mới mà tab `1. MOVE COMMAND` bị trống, mở tab `3. SETTINGS` → chọn **`FIX MOVE COMMAND (AUTO-DETECT P1 & P2 NOW)`** để game tự quét lại nhân vật P1 & P2.

## Hướng dẫn chọn nhân vật ẩn

Nếu bạn dùng bộ dữ liệu mở rộng **96 nhân vật** (lưới chọn `11×11` gồm 8 hàng hiển thị + **3 hàng ẩn bên dưới**):

1. Tại màn hình **Chọn nhân vật (Character Select)**, di chuyển con trỏ xuống **hàng dưới cùng đang hiển thị (Hàng 8)**.
2. **Tiếp tục bấm Xuống (`↓`)** — con trỏ sẽ đi xuống dưới khung hình vào **3 hàng nhân vật ẩn (Hàng 9, 10 và 11)**!
3. **Mẹo đi tắt cực nhanh:** Vì lưới chọn hỗ trợ cuộn vòng (`wrapping = 1`), từ **Hàng 1 trên cùng** bạn chỉ cần bấm **Lên (`↑`)** là nhảy thẳng xuống **Hàng ẩn cuối cùng (Hàng 11)**.
4. Quan sát ảnh đại diện (portrait) và tên nhân vật hiện ở khung xem trước bên cạnh, sau đó bấm **`A` / `B`** (hoặc nút đánh bất kỳ) để chọn.

> **Các nhân vật nổi bật ở hàng ẩn:** Dàn Dragon Ball Super & Movie (Goku Bản Năng Vô Cực, Vegeta Bản Ngã Tối Thượng, Beast Gohan, Orange Piccolo, Gogeta Blue, Vegito Blue, Golden Frieza, Jiren, Thần Hủy Diệt Beerus, Goku Black, Merged Zamasu, Hit, Broly SSJ4, Tapion, Turles, Cooler, Janemba, Bojack...) cùng các nhân vật khách mời đặc biệt (Jotaro, Kenshiro, Kenshin, Negan, Constantine, Spawn, Scorpion, Naruto, Guts, CJ, Kamen Rider Decade, Freddy, Jason).

## Lỗi đã biết & Cách báo lỗi

- **Không hỗ trợ Applet Mode (Album):** Bắt buộc mở qua Title Override (giữ `R` khi vào một game bất kỳ).
- **Chỉ hỗ trợ nhân vật WinMUGEN (`SFFv1`):** Các nhân vật MUGEN 1.0/1.1 định dạng `SFFv2` không tương thích.
- Nếu gặp crash hoặc lỗi hiển thị, vui lòng tạo [GitHub Issue](../../issues/new/choose) theo mẫu **Bug Report**, ghi rõ phiên bản port (`v1.4.6`), đời máy/FW/Atmosphere, cách tái hiện lỗi và đính kèm log tại `sdmc:/atmosphere/crash_reports/` (nếu bị văng game).

## Tác giả & Ghi công

- **Game gốc:** Dragon Ball Z Mugen Edition 2008 (WinMUGEN / Elecbyte)
- **Tác giả bản Port:** Bonano
- **Công cụ & Thư viện:** devkitPro (`devkitA64`), `libnx`, `SDL2`, `dr_mp3`, `stb_vorbis`
