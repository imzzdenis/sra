# Yamaha `.STY`/`.PRS` Style File 格式 — 參考文件

本函式庫對 Yamaha「Style File」格式（`.sty`，以及使用完全相同容器格式的 `.prs` Pro Style 變體）的規格參考文件。

本文件涵蓋本函式庫直接實作的部分——主要是檔案結構、Tempo 與 Time Signature 的處理。這不是格式的完整轉錄；關於 `sty.c` 實際實作了哪些更完整的內容（CASM 聲道標籤／重映射、區段排序的 scope 決定、每區段的 setup 重播行為等），見 `sty.h` 的檔案標頭註解。

## 檔案結構

一個 style file 是一個標準的 SMF format-0 檔案（「MIDI 區段」——MThd ＋剛好一個 MTrk，使用一般的 delta-time／running-status／meta-event 編碼），後面接著零個或多個外型與一般 SMF「外來 chunk」(alien chunk) 相同的自我描述擴充 chunk（4 位元組 ASCII id、4 位元組 big-endian 長度、該長度的資料位元組）：

| Chunk | 內容 |
|---|---|
| `CASM` | 聲道對聲部的對應關係、靜音／移調規則 |
| `OTSc` | One Touch Setting 預設組合 |
| `FNRc` | Music Finder 資料庫 |
| `MHhd` | 罕見，用途未見記載 |

因為這些全部共用一般 SMF 外來 chunk 的外型，一般的 SMF 讀取器本來就能正確解析 MIDI 區段，並依照 SMF 規格默默跳過其餘部分。

在 MIDI 區段裡，每一個 style part 的音樂內容（Intro A、Main A、Fill In AA、Ending A⋯⋯）都存在同一個共用的 MIDI track 裡。一個 Marker meta-event（文字即該 part 的名稱，例如 `"Main A"`）標記該 part 的資料從哪裡開始，一路延續到下一個任何種類的 marker 為止。

最前面的第一小節則放置 setup 用的 marker：`"SFF1"`／`"SFF2"`（格式版本）後面接著以 Track Name meta-event 記錄的 style 名稱，然後是 `"SInt"` 後面接著 Program Change／Control Change／SysEx 事件，在任何 style part 播放之前先建立好每個聲道的預設樂器、音量、pan、reverb 與 chorus。

8 個伴奏聲部——Sub Rhythm、Rhythm、Bass、Chord 1、Chord 2、Pad、Phrase 1、Phrase 2——在這一個 track 裡固定對應 MIDI 聲道 9–16。

## Tempo（拍速）

**Set Tempo 這個 meta-event（`0xFF 0x51`）並不是整個檔案只出現一次的常數值。** 一個 style file 通常帶有很多個，但只有最前面那一個——在 setup 區塊裡、任何區段 marker 之前——才是這個 style 的名目拍速。

後面那些是真正的拍速曲線，不是多餘的重複宣告：

| 區段種類 | Set Tempo 的用法 |
|---|---|
| Setup 區塊 | 剛好一個，即該 style 的名目拍速 |
| Ending | 常帶有漸慢曲線（數個事件構成的下降斜坡）|
| Intro | 偶爾帶有自己的曲線 |
| Main、Fill In | 不會帶 |

有些檔案也會在區段交界處原值重述 setup 的數值；這種重述在音樂上沒有任何變化。

**本轉換器的行為**：`sty_to_smf()` 只擷取並輸出 setup 區塊裡的那一個 Set Tempo 值，放在輸出的 tick 0，忽略後面每一個。各區段各自的拍速曲線刻意不重現，與 `stl_to_smf()`「全檔案固定單一拍速」的輸出方式一致。

## Time Signature（拍號）

**與 Tempo 不同，Time Signature 是整個檔案只出現一次的常數值。** 一個 style file 帶有剛好一個 Time Signature meta-event（`0xFF 0x58`），位於 setup 區塊，適用於每一個區段。`sty_to_smf()` 會把這一個事件原封不動複製到輸出的 tick 0。

## CASM `RTR` → SRA `GCV`（`CC 110`）

在 `CASM`（`Ctab` / `Ctb2` 的 `range_mid`）中，`RTR`（Retrigger Rule）定義了換和弦時持續音的處理方式，本轉換器依此輸出三段式 `CC 110`（GCV）：

| `RTR` | 規格意義 | `CC 110` (GCV) | 引擎行為 |
|---|---|---|---|
| `0x00` | Stop | `0` | 非持續音（不追蹤、不重發） |
| `0x01` | Pitch shift | `64` | 持續音，**同音保留**（相同實際音高不斷音） |
| `0x02` | Pitch shift to root | `64` | 持續音，**同音保留**（相同實際音高不斷音） |
| `0x03` | Retrigger | `127` | 持續音，**重新發音**（先關舊音再重發） |
| `0x04` | Retrigger to root | `127` | 持續音，**重新發音**（先關舊音再重發） |

## 參考實作

- `libsracore/sty.h` / `libsracore/sty.c` — C99 的讀取器與轉換器。
- `libsracore/smf.h` / `libsracore/smf.c` — 解析 MIDI 區段所用的獨立 SMF 1.0 讀寫器。

## 感謝清單

沒有以下這些，這份格式說明不會存在。作者在此致謝。

- **「Style Files — Introduction and Details」v2.1**（`StyleFileDescription_v21.pdf`），作者 **Peter Wierzba** 與 **Michael P. Bedesem** — 本格式說明所依據的社群規格書。
- **`RP-001_v1-0_Standard_MIDI_Files_Specification_96-1-4.pdf`** — MMA 的「Standard MIDI Files 1.0」規格書，本格式的容器與其 MIDI 區段即建立在此之上。
