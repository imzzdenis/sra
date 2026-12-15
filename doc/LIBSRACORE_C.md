# `libsracore` 公開 API 開發參考文件

`libsracore` 是 SRA（Software-based Real-time Arranger）的跨平台即時自動伴奏核心引擎。所有內部狀態皆封裝於不透明指標 `SraCore *` 背後，公開介面定義於 `src/libsracore/sracore.h`。

---

## 1. 快速上手與生命週期

建立實例與載入節奏為**兩步驟**設計（`sracore_init()` 不要求工作目錄存在 `style0.*`）：

```c
#include "sracore.h"

SraCore *sra = sracore_create();
sracore_set_callbacks(sra, &cb);      /* on_error 與 on_timer 為必填 */
sracore_set_channel(sra, 0, 0);       /* 主旋律 MIDI 通道 0..15 與控制偏移半音數 */

if (sracore_init(sra) == 0) {         /* 純實例初始化（若有 ctrl.cfg 會一併載入） */
    /* 第二步：從檔案或記憶體資料流載入節奏 */
    if (sracore_load_style(sra, 0) /* 或 sracore_load_style_memory(sra, buf, len, SRA_SRC_AUTO) */) {
        sracore_command(sra, SRA_CMD_START);
    }
}

/* 即時主迴圈（需在宿主同一把互斥鎖內呼叫） */
sracore_step(sra);
while (sracore_drain_output(sra, msg) > 0) {
    /* 送出 1..3 bytes MIDI 訊息 */
}

sracore_destroy(sra);
```

### 執行緒與鎖（Mutex）規範
- `libsracore` **內部不鎖 mutex**。
- **必須共用同一把 critical section / mutex 保護的函式**：`sracore_step()`、`sracore_midi_in()`、`sracore_midi_ctrl_in()`、`sracore_drain_output()`、`sracore_command()`、`sracore_set_tempo()`、`sracore_command_by_name()`、`sracore_load_style()`、`sracore_load_style_memory()`、`sracore_is_ahead()`。
- **可安全從 UI／其他執行緒讀取的函式**：`sracore_chord_name()`、`sracore_tempo()`、`sracore_beats_per_bar()`、`sracore_note_value()`、`sracore_current_beat()`、`sracore_beat_str()`、`sracore_last_error()`、`sracore_should_quit()`。`sracore_get_status()` 若放在同一把鎖內呼叫，可確保拿到完全同步的快照。

---

## 2. 生命週期與初始化函式

| 函式 | 說明 |
|---|---|
| `SraCore *sracore_create(void)` | 配置並清零初始化一個 `SraCore` 實例；記憶體不足回傳 `NULL`。 |
| `void sracore_destroy(SraCore *sra)` | 釋放所有資源（含節奏緩衝區與回滾備份）。 |
| `void sracore_set_channel(SraCore *sra, int channel, int offset)` | 設定主旋律 MIDI 通道（`0..15`，實務建議 `0` 或 `3`）與鍵盤控制區半音偏移（`12 * ctrl_offset`）。須於 `sracore_init()` 前呼叫。 |
| `void sracore_set_split_point(SraCore *sra, int note)` | 設定左右手分鍵點 MIDI 音高（限制於 `1..127`，預設 `60` = C4）。嚴格小於此音高者作為左手和弦偵測，大於等於此音高者作為右手旋律；於 `sracore_init()` 前後皆可呼叫。 |
| `int sracore_get_split_point(const SraCore *sra)` | 取得目前的分鍵點 MIDI 音高（`1..127`，預設 `60`）。 |
| `void sracore_set_callbacks(SraCore *sra, const SraCallbacks *cb)` | 安裝回呼函式指標與 `userdata`。須於 `sracore_init()` 前呼叫。 |
| `int sracore_init(SraCore *sra)` | 配置內部緩衝區、載入選配的 `ctrl.cfg`、設定預設時序（`120 BPM`、`4/4` 拍）、執行 `sra_reset(sra, 0)`，並透過 `on_timer` 初始化時鐘。**不會**載入任何節奏檔。成功回傳 `0`，記憶體不足回傳 `1`。 |

---

## 3. 回呼函式（`SraCallbacks`）

```c
typedef struct {
    SraChordCb   on_chord;     /* 可為 NULL */
    SraTempoCb   on_tempo;     /* 可為 NULL */
    SraTimeSigCb on_time_sig;  /* 可為 NULL */
    SraBeatCb    on_beat;      /* 可為 NULL */
    SraErrorCb   on_error;     /* 不可為 NULL */
    SraTimerCb   on_timer;     /* 不可為 NULL */
    SraQuitCb        on_quit;         /* 可為 NULL */
    SraChordDetectCb on_chord_detect; /* 可為 NULL */
    void            *userdata;
} SraCallbacks;
```

| 回呼函式 | 簽章 | 觸發時機與注意事項 |
|---|---|---|
| `on_timer` | `void (*)(SraCore *sra, void *userdata)` | **必填。** 於 `sracore_init()` 與 `sracore_step()` 內呼叫，實作內必須呼叫 `sracore_set_now_usec(sra, usec)` 填入單調微秒時間。 |
| `on_error` | `void (*)(SraCore *sra, int code, void *userdata)` | **必填。** 發生配置失敗或載入節奏錯誤（錯誤碼 `1..7`）時呼叫。載入失敗皆可恢復，會自動回滾至上一個正常節奏。 |
| `on_chord` | `void (*)(SraCore *sra, void *userdata)` | 和弦名稱變更時觸發（停止或放開和弦時會變為 `""`）。 |
| `on_tempo` | `void (*)(SraCore *sra, void *userdata)` | 速度變更時觸發（載入節奏、`TEMPO_UP/DOWN`、`SET_TEMPO`）。 |
| `on_time_sig` | `void (*)(SraCore *sra, void *userdata)` | 載入節奏並更新 `beats_per_bar` / `note_value` 時觸發。 |
| `on_beat` | `void (*)(SraCore *sra, void *userdata)` | 播放中拍數切換（`1..beats_per_bar`）或停止歸 `0` 時觸發。**重要特性**：每小節第 1 拍會**先**觸發 `on_beat`，之後才送出該小節音符；若宿主在 `on_beat` 中停止或結束舊實例，不會產生該小節任何音符（可實現雙實例無縫切換）。 |
| `on_quit` | `void (*)(SraCore *sra, void *userdata)` | 收到 `SRA_CMD_QUIT` 時觸發。呼叫 `on_quit` 前引擎已先停止播放並將 All Notes Off 寫入輸出佇列，外層退出前應先 `sracore_drain_output()` 推出關音訊息。 |
| `on_chord_detect` | `int (*)(SraCore *sra, const SRABYTE *notes, int count, void *userdata)` | 可選的外層和弦辨識覆寫 hook。`notes` 為依音高由低到高排列的 `count` 個已按下和弦區 MIDI 音符。在函式內呼叫 `sracore_set_chord()` 並回傳非 `0` 即可覆寫內建辨識邏輯；回傳 `0` 則繼續由 `libsracore` 內建演算法處理。 |

---

## 4. 即時步進、時鐘與 MIDI 輸入／輸出

| 函式 | 說明 |
|---|---|
| `void sracore_step(SraCore *sra)` | 推進一個時間切片（內部呼叫 `on_timer`，處理節奏時序、段落切換與和弦聲部）。 |
| `void sracore_set_now_usec(SraCore *sra, long usec)` | 更新引擎目前時間（微秒），供 `on_timer` 內呼叫。 |
| `long sracore_get_now_usec(const SraCore *sra)` | 取得最後一次設定的微秒時間。 |
| `int sracore_is_ahead(const SraCore *sra)` | 非 `0` 表示引擎領先真實時間、尚未到下一個 tick，執行緒可安心讓出 CPU（例如 sleep 1 ms）。 |
| `void sracore_midi_in(SraCore *sra, SRABYTE raw_status, SRABYTE data1, SRABYTE data2)` | 送入主鍵盤解碼後的 MIDI 訊息。會先比對 `ctrl.cfg` 的 `MIDIIN_SRA_CMD_*` 規則；未配對者才進入和弦偵測與 `key_ch` 主旋律發聲。 |
| `int sracore_midi_ctrl_in(SraCore *sra, SRABYTE raw_status, SRABYTE data1, SRABYTE data2)` | 送入專用 MIDI CTRL 裝置的 MIDI 訊息。僅比對 `ctrl.cfg` 的 `CTRL_SRA_CMD_*` 規則（保留原始通道），**永遠不發聲、也不產生輸出事件**。配對成功回傳 `1`，否則回傳 `0`。 |
| `int sracore_drain_output(SraCore *sra, SRABYTE buf[3])` | 從輸出佇列取出一筆 MIDI 訊息（`1..3` bytes），佇列空時回傳 `0`。會過濾內部 GCV/NTR/HighKey（`CC 110..112`）並對重複的 PC/PB/CC/NoteOff 去重（`CC 120` 與 `CC 123` 永不捨棄）。 |
| `void sracore_set_chord(SraCore *sra, int root, int bass, ChordTypeId type)` | 套用和弦設定（通常於 `on_chord_detect` 內呼叫）：`root` 為 `0..11`（C..B）、`bass` 為 `0..11`（或傳 `< 0` 依 `on_bass` 自動取最低按鍵或 `root`）、`type` 為 `ChordTypeId`（`0..CHORD_COUNT-1`）。 |

---

## 5. 節奏載入（`sracore_load_style*`）

支援 `.mid`（SRA Format A / B）、Roland `.stl` 與 Yamaha `.sty` / `.prs`。

| 函式 | 說明 |
|---|---|
| `int sracore_load_style(SraCore *sra, int style_num)` | 從目前工作目錄載入 `style<N>.mid/.stl/.sty/.prs`（`N = 0..127`）。成功回傳 `1`，失敗回傳 `0`（觸發 `on_error` 並回滾）。 |
| `int sracore_load_style_memory(SraCore *sra, const void *data, size_t len, SraStyleSource src_type)` | 從記憶體位元組串流載入節奏（`data != NULL` 且 `len > 0`）。函式返回後外層即可自行釋放 `data`。成功回傳 `1`，失敗回傳 `0`（觸發 `on_error` 並回滾）。 |

### `SraStyleSource`
- `SRA_SRC_AUTO` — 自動偵測 `.mid`（Format A/B）、`.stl` 或 `.sty`/`.prs`
- `SRA_SRC_MID` — Standard MIDI File（SRA Format A/B）
- `SRA_SRC_STL` — Roland `.STL`
- `SRA_SRC_STY` — Yamaha `.STY` / `.PRS`

### 節奏載入錯誤碼
| 錯誤碼 | 說明 |
|---|---|
| `1` | 找不到檔案、無法讀取、空資料流或記憶體不足 |
| `2` | 節奏格式無效或轉換失敗 |
| `3` | 參數超出範圍（tempo / beat / IL / ML / EL） |
| `4` | 使用無效的 MIDI 通道 |
| `5` | 小節資料不完整 |
| `6` | 小節總數與 IL / ML / EL 不符 |
| `7` | 資料量超過內部緩衝區上限（`STYLESIZE`） |

---

## 6. 狀態查詢與快照（`sracore_get_status`）

### 單項顯示查詢函式
- `const char *sracore_chord_name(const SraCore *sra)` — 目前和弦字串（如 `"Cm7"`、`""`）。
- `SRABYTE sracore_tempo(const SraCore *sra)` — 目前速度 BPM（`20..250`）。
- `SRABYTE sracore_beats_per_bar(const SraCore *sra)` — 拍號分子（`1..18`）。
- `SRABYTE sracore_note_value(const SraCore *sra)` — 拍號分母（`2, 4, 8, 16`）。
- `int sracore_current_beat(const SraCore *sra)` — 目前拍數（`1..beats_per_bar`），停止時為 `0`。
- `const char *sracore_beat_str(const SraCore *sra)` — 拍數指示字串（如 `"@.."`、`".@."` 或 `""`）。
- `int sracore_last_error(const SraCore *sra)` / `void sracore_clear_error(SraCore *sra)` — 讀取／清除最近錯誤碼。
- `int sracore_should_quit(const SraCore *sra)` — 是否已請求退出。

### 統一狀態快照（`sracore_get_status`）
```c
int sracore_get_status(const SraCore *sra, SraStatus *out);
```
一次將完整引擎狀態拷貝進外層配置的 `SraStatus`（成功回傳 `1`，`sra` 或 `out` 為 `NULL` 回傳 `0`）：

| 分類 | 欄位 |
|---|---|
| **節奏與基本資訊** | `style_loaded`、`style_name[16]`、`tempo`、`beats_per_bar`、`note_value`、`section_bars[18]`（各槽位小節數，`0` 表示無該段落） |
| **播放與段落進度** | `playing`、`sync_start`、`fadeout`、`fill_pending`、`ie_pending`、`active_slot`（`0..17`，停止時 `-1`）、`pending_main_slot`（`-1` 無預約）、`current_bar`（1-based，停止時 `0`）、`total_bars`、`current_beat`、`beat_str[20]` |
| **和弦狀態** | `chord_name[12]`、`chord_active` |
| **聲部與功能開關** | `part_mbass`、`part_acc`、`part_acc_bass`、`part_drum`、`midi_clock`、`fill_switch`、`chord_mode`、`func_mode`、`on_bass` |
| **音高／音色／通道** | `key_channel`（`0..15`）、`transpose`（`-6..+6`）、`octave_offset`（`-12/0/+12`）、`lower_octave_offset`（`-12/0/+12`）、`melody_patch`（`0..127`） |
| **錯誤／結束** | `last_error`、`should_quit` |

---

## 7. 指令介面與 `SraCommand`（`SRA_CMD_*`）

### 指令呼叫函式
- `int sracore_command(SraCore *sra, SraCommand cmd)` — 以列舉值觸發指令；成功回傳 `1`（若尚未載入節奏，啟動 `SRA_CMD_START` 會回傳 `0`）。
- `int sracore_set_tempo(SraCore *sra, int bpm)` — 直接設定速度（限制在 `20..250` BPM）。
- `int sracore_command_by_name(SraCore *sra, const char *name)` — 以名稱字串（不分大小寫）觸發指令，支援 `"START"`、`"FILL_C"`、`"LOAD_STYLE 12"`、`"SET_TEMPO 128"` 等。
- `const char *sracore_command_name(SraCommand cmd)` — 取得指令標準名稱，超出範圍回傳 `NULL`。

### 完整 `SraCommand` 列表（共 38 個指令）
所有段落／過門／Break 指令皆不區分 Format A/B，統一依各區段 `section_bars[slot] > 0` 自動候補回退：

| 列舉值 | 字串名稱 | 功能說明 |
|---|---|---|
| `SRA_CMD_START` | `START` | 切換開始／停止播放（未載入節奏時啟動會回傳 `0`）。 |
| `SRA_CMD_STOP` | `STOP` | 停止播放（若正在播放中）。 |
| `SRA_CMD_SYNC_START` | `SYNC_START` | 停止時：設定同步啟動（等待下一個和弦輸入即開始）。播放中：清除目前和弦並切斷 ACC/ACCBASS，鼓組與區段流程持續運行。 |
| `SRA_CMD_INTRO_ENDING_A` | `INTRO_ENDING_A` | 預約 Intro A（停止時）或 Ending A（播放時）。 |
| `SRA_CMD_INTRO_ENDING_B` | `INTRO_ENDING_B` | 預約 Intro B / Ending B（無資料則回退 `B -> A`）。 |
| `SRA_CMD_INTRO_ENDING_C` | `INTRO_ENDING_C` | 預約 Intro C / Ending C（無資料則回退 `C -> B -> A`）。 |
| `SRA_CMD_INTRO_ENDING_D` | `INTRO_ENDING_D` | 預約 Intro D / Ending D（無資料則回退 `D -> C -> B -> A`）。 |
| `SRA_CMD_BREAK` | `BREAK` | 觸發 Break（slot 17）；若無 Break 資料則維持目前映射的 Fill-In。 |
| `SRA_CMD_FILL_A` | `FILL_A` | 觸發 Fill-In A；`fill_switch` 開啟時過門後進 Main B。 |
| `SRA_CMD_FILL_B` | `FILL_B` | 觸發 Fill-In B；`fill_switch` 開啟時進 Main C（無 Main C 則回 Main A）。 |
| `SRA_CMD_FILL_C` | `FILL_C` | 觸發 Fill-In C（無資料回退 A）；`fill_switch` 開啟時進 Main D（無資料回退 B）。 |
| `SRA_CMD_FILL_D` | `FILL_D` | 觸發 Fill-In D（無資料回退 B）；`fill_switch` 開啟時進 Main C（無資料回退 A）。 |
| `SRA_CMD_MAIN_A` | `MAIN_A` | 不經過門直接切換至 Main A（下一小節生效）。 |
| `SRA_CMD_MAIN_B` | `MAIN_B` | 不經過門直接切換至 Main B（下一小節生效）。 |
| `SRA_CMD_MAIN_C` | `MAIN_C` | 不經過門直接切換至 Main C（無資料回退 Main A）。 |
| `SRA_CMD_MAIN_D` | `MAIN_D` | 不經過門直接切換至 Main D（無資料回退 Main B）。 |
| `SRA_CMD_FADEOUT` | `FADEOUT` | 切換淡出（Fade Out）。 |
| `SRA_CMD_TEMPO_UP` | `TEMPO_UP` | 速度 +1 BPM（上限 250）。 |
| `SRA_CMD_TEMPO_DOWN` | `TEMPO_DOWN` | 速度 -1 BPM（下限 20）。 |
| `SRA_CMD_CHORD_MODE` | `CHORD_MODE` | 切換和弦偵測模式。 |
| `SRA_CMD_TOGGLE_MBASS` | `TOGGLE_MBASS` | 開關 Manual Bass 聲部。 |
| `SRA_CMD_TOGGLE_ACC` | `TOGGLE_ACC` | 開關伴奏聲部。 |
| `SRA_CMD_TOGGLE_ACCBASS` | `TOGGLE_ACCBASS` | 開關自動貝斯聲部。 |
| `SRA_CMD_TOGGLE_DRUM` | `TOGGLE_DRUM` | 開關鼓組聲部。 |
| `SRA_CMD_TOGGLE_CLOCK` | `TOGGLE_CLOCK` | 開關 MIDI Clock（`0xF8`/`0xFA`/`0xFC`）輸出。 |
| `SRA_CMD_TOGGLE_FILL_SWITCH` | `TOGGLE_FILL_SWITCH` | 開關過門後是否切換 Main 段落（預設開啟）。 |
| `SRA_CMD_RESET` | `RESET` | 送出 MIDI 重置（16 聲道 `CC #123` All Notes Off、伴奏 Pitch Wheel 歸中、各聲道 CC7/CC11/CC91、`LOWER`/`MBASS` 預設音色，以及選配 `sra_init.hex`）。 |
| `SRA_CMD_OCTAVE_SHIFT` | `OCTAVE_SHIFT` | 循環切換主旋律鍵盤八度偏移（`-12 / 0 / +12`）。 |
| `SRA_CMD_LOWER_OCTAVE_SHIFT` | `LOWER_OCTAVE_SHIFT` | 循環切換 Lower 聲部八度偏移（`-12 / 0 / +12`）。 |
| `SRA_CMD_TRANSPOSE_UP` | `TRANSPOSE_UP` | 移調 +1 半音（上限 +6）。 |
| `SRA_CMD_TRANSPOSE_DOWN` | `TRANSPOSE_DOWN` | 移調 -1 半音（下限 -6）。 |
| `SRA_CMD_PATCH_UP` | `PATCH_UP` | 主旋律音色 +1（上限 127）。 |
| `SRA_CMD_PATCH_DOWN` | `PATCH_DOWN` | 主旋律音色 -1（下限 0）。 |
| `SRA_CMD_SET_TEMPO` | `SET_TEMPO` | 直接設定速度（`20..250` BPM；可透過 `sracore_set_tempo()` 或 `ctrl.cfg` 的 `CC * 2`）。 |
| `SRA_CMD_FUNC_MODE_ON` | `FUNC_MODE_ON` | 進入 Function 模式。 |
| `SRA_CMD_FUNC_MODE_OFF` | `FUNC_MODE_OFF` | 離開 Function 模式。 |
| `SRA_CMD_QUIT` | `QUIT` | 先停止／送出 All Notes Off，再觸發 `on_quit` 與 `sracore_should_quit()`。 |
| `SRA_CMD_TOGGLE_ON_BASS` | `TOGGLE_ON_BASS` | 切換 On Bass（分數和弦／轉位低音）開關（亦支援別名 `"ON_BASS"`）。 |
| `SRA_CMD_COUNT` | — | 列舉數量哨兵值（`38`），代表有效指令總數（不可執行）。 |

---

## 8. `ctrl.cfg` MIDI 對應設定格式

`sracore_init()` 會從目前工作目錄載入 `ctrl.cfg`（缺檔不報錯）：
- `MIDIIN_SRA_CMD_<NAME>=Ch<1..16> <NoteOn|NoteOff|CC> <0..127> [0..127]`：由 `sracore_midi_in()` 比對觸發。
- `CTRL_SRA_CMD_<NAME>=Ch<1..16> <NoteOn|NoteOff|CC> <0..127> [0..127]`：由 `sracore_midi_ctrl_in()` 比對觸發。
- 針對 `CC` 事件，省略第 4 個數值時可匹配任意 CC 值（`0..127`）；用於 `SET_TEMPO` 時速度為 `data2 * 2`。
