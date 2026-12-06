# .STL Style/Pattern 檔案格式

這是一份逆向工程整理出來的規格（非官方文件）。各欄位的確定程度不同——見〈[信心等級總表](#信心等級總表)〉。

逆向工程的對象是 Roland 官方 `StlConv.exe` 與 `StlConv3.exe`（「Style Converter」／「Style Converter 3」）工具產生的檔案,以及這兩個工具的說明書——說明書是 arrangement 播放順序與聲部正式名稱的第一方依據。

參考實作：`libsracore/stl.h` / `libsracore/stl.c`。

## 檔案子版本

不同匯出年代、工具與廠牌產生的檔案共用下面描述的完全相同的檔案結構,但在兩方面有差異：

- **容器開頭的 2-byte magic**（見〈[檔案 Header](#檔案-header-byte-0-57)〉）：已知有 `G8` 與 `EV` 兩種。兩者的內部結構——header 欄位配置、三張表格、sentinel 與 special record 的判斷邏輯——完全一致,研判是另一個廠牌沿用同一套底層格式。
- **標記「未使用 slot」的值**（見〈[Address Table](#address-table-offset-58-1593)〉）。這**不是**固定常數：不同匯出工具會寫入不同的垃圾值,有些甚至是實質上任意的值。因此讀取器必須用「這個位址能不能解析出合法的 special record」來判斷,絕不能比對已知值清單——見〈[index `nr` 代表什麼](#index-nr-代表什麼)〉。

另外,一個檔案可能是**兩份**這種結構前後相接,用來存放 4-variation 的 style——見〈[第二份子容器](#第二份子容器4-variation-style)〉。

Style 名稱欄位會用空白字元或 NUL byte 填充,兩種都存在,填充字元本身不帶任何意義。

## 檔案 Header（byte 0-57）

| Offset | 大小 | 欄位 | 說明 |
|---|---|---|---|
| 0-17 | 18 bytes | Style 名稱 | ASCII,用空白或 NUL byte 填充。以 2 個字元的 magic 開頭——`G8` 或 `EV`,兩者結構完全相同（見〈[檔案子版本](#檔案子版本)〉）——後面接人類可讀的 style 名稱。 |
| 18 | 1 byte | `header_field_18` | 已知範例裡固定是 `120`（`0x78`）。意義未解。 |
| 19 | 1 byte | `header_field_19` | 已知範例裡固定是 `0`。意義未解。 |
| 20-21 | 2 bytes | Tempo | Big-endian uint16 除數,見〈[Tempo](#tempo)〉。 |
| 22-23 | 2 bytes（LE u16） | — | 已知範例裡固定是 `120`（`0x0078`）。沒有使用;意義未解。 |
| 24-55 | 16 × 2 bytes | 拍號 | 16 組 `(nn, dd)` byte pair,對應 16 個歷史「段落」slot。`nn`/`dd` 遵循 SMF Time Signature meta-event 的編碼慣例（`dd` 是分母的 2 次方指數）。同一個檔案裡這 16 筆全部相同——一個 style 從頭到尾只有一種拍號。 |
| 56-57 | 2 bytes | Marker | 固定是 `00 03`。用途未解。 |

## Address Table（offset 58-1593）

384 筆 `uint32` little-endian 項目（`58 + 4×nr`,`nr` = 0..383）。每一筆 `nr` 不是：

- 一個代表「這個 slot 未使用」的 **sentinel**。**沒有固定的 sentinel 值。** 不同匯出工具寫入不同的垃圾值——`0x0A00418C`、`0x8C0A6F4C`、`0xFFFFFFFF`、`0x004227C8`、`0x0A0074AC`、`0x0A005788`、`0x50617520` 都是已知的,有些工具甚至寫入實質上任意的值。因此 sentinel 只能反過來定義：一個位址**沒有**解析出合法的 record（超出範圍,或它指到的位元組不是合法的 special record,見下一個 bullet）時,它就是 sentinel。本讀取器直接檢查這個條件,不維護已知值清單。
- 就是一個指向檔案裡其他位置的 **byte offset**,該處是某個 track 資料的起始點（該處 record 的第 2 個 byte 高位元恆為 1——見〈[Track Record 格式](#track-record-格式)〉）。

### index `nr` 代表什麼

剛好有 384 = 8 個聲部 × 8 種段落代碼 × 2 種（basic/advanced）× 3 種和弦類型 個 slot：

```
nr                = part * 48 + within            (within = 0..47)
chord_type        = within % 3
arrangement_group = within / 3                     (0..15)
advanced          = arrangement_group > 7
arrangement_code  = arrangement_group & 7           (0..7)
```

**part**（`nr / 48`）：

| part | 值 |
|---|---|
| 0 | Drums（鼓組） |
| 1 | Bass（貝斯） |
| 2 | Ac1 |
| 3 | Ac2 |
| 4 | Ac3 |
| 5 | Ac4 |
| 6 | Ac5 |
| 7 | Ac6 |

Ac1-Ac6 是 6 個通用的和聲類伴奏聲部（和弦/pad/phrase 類樂器）;「Ac1」~「Ac6」是這份文件自己取的暫定名稱。Roland 官方的「Style Converter」工具說明書給出的正式名稱是「Backing 1」~「Backing 6」(另外兩個聲部官方叫「Backing bass」跟「Backing drums」)。

**arrangement_code**（0-7）：

| 代碼 | 名稱 |
|---|---|
| 0 | Intro |
| 1 | Original（「主要」變化型） |
| 2 | Variation |
| 3 | Variation2 *（見下文）* |
| 4 | Fill → Original |
| 5 | Fill → Variation |
| 6 | Fill → Variation2 *（見下文）* |
| 7 | Ending |

代碼 3 跟 6 命名為「第二個 Variation」以及通往它的 Fill,命名方式跟代碼 2／5 一致。若檔案在這兩個代碼底下有資料,那筆資料會跟 Variation／Fill→Variation 一模一樣——要嘛位址表直接指向完全相同的位置,要嘛位址不同但位元組內容完全相同。所以 `stl_to_smf()` 不把代碼 3、6 排進播放清單:放進去只會重複播放已經播過的內容。真正的 4-variation 機制見〈[第二份子容器](#第二份子容器4-variation-style)〉。

`advanced`（0/1）是另一組跟基礎版並存的 0-7 段落代碼。

**chord_type**（`nr % 3`）：0＝Major、1＝minor、2＝seventh（7th）。很多 part/arrangement 組合的 3 個和弦類型會共用完全相同的位址（跟和弦無關的聲部,例如鼓組）;和聲類聲部（bass、ac1-ac6）通常有 3 個各自獨立的位址。

### 宣告長度表（offset 1594-2361）

384 筆 `uint16` LE,緊接在 address table 之後。第 `nr` 筆的低位 byte 用 `2×小節數−1` 編碼一個宣告長度（所以能乾淨解出來時必定是奇數）,這裡的「小節」是**固定 480 tick**（120 PPQN 下的 4 拍）,**跟檔案自己宣告的拍號無關**。解碼公式：

```
declared_bars = (low_byte + 1) / 2      (僅當 low_byte 是奇數時成立)
```

一個 slot 的實際音符內容會落在它宣告的長度以內。同一個實體 track 底下的所有 slot 通常宣告相同的長度（一個 arrangement 段落一個宣告長度）,**但 `Ending` 段落是例外**——不同聲部,有時甚至同一聲部的不同和弦類型,經常宣告不同的長度,對應到那個聲部自己實際音符內容的長度不同。high byte 沒辦法單純用宣告長度解釋,目前沒有解讀。

### Length Table（offset 2362-3129）

384 筆 `uint16` LE,緊接在 address table 之後。第 `nr` 筆的低位 byte 用 `2×小節數−1` 編碼一個宣告長度（所以能乾淨解出來時必定是奇數）,這裡的「小節」是**固定 480 tick**（120 PPQN 下的 4 拍）,**跟檔案自己宣告的拍號無關**。解碼公式：

Track 資料本身從檔案 offset 3130（或之後）開始（固定 header 加上三張 384 筆的表格總共剛好是 3130 bytes：`58 + 4×384 + 2×384 + 2×384`）。

## 第二份子容器（4-variation Style）

**有些 `.STL` 檔案其實是把上面整套結構(header 到長度表,加上它們指到的全部 track 資料)完完整整重複兩份,前後相接塞進同一個實體檔案,中間沒有空隙,結尾也沒有多餘的位元組。** 第二份的起點,就是第一份位址表裡「位址+長度」算出來最大值的那個位置,緊接著開始——第二份自己也是從 `G8` magic 開始,接著是一模一樣(逐位元組相同)的 header 跟拍號表,再接著是它自己獨立的一整套位址/宣告長度/長度表——裡面所有的 offset 都是相對於**它自己的起點**算的,不是相對於整個檔案。

**為什麼會有這種設計**:這個格式規定每種段落有**四種**變化（Intro/Main/Fill/Ending 各四種）,不是單一容器能表示的兩種（Basic/Advanced）。做法不是為了多出來的兩種發明新的檔案結構,而是直接把一整份舊格式的容器接在後面,讓 4 種變化分別散佈在**兩份**容器各自的 Basic/Advanced 軸上——每份容器各裝 2 種。

**第二份容器裝什麼**:

- **Main 類型內容（`Original`／`Variation`）永遠不會出現。**
- **Fill 類型內容可能出現**,而且只出現在第二份容器的 Basic 軸。出現時,`Fill→Variation` 與 `Fill→Original` 永遠一起出現,不會只有其中一種。
- Intro 與 Ending 內容是第二份容器的正常負載。

**目前還沒確立的部分**:「VARIATION 1-4」編號一般情況下如何對應到(容器, Basic/Advanced)的組合。長度相同的變化無法用檢視的方式分辨。




`stl_to_smf()` 的做法是:如果偵測到第二份容器,就在第一份容器的完整播放走訪結束之後,緊接著把第二份容器也完整走訪一遍、接到同一條共用時間軸上,每個聲部沿用同一條輸出 track——而不是去聲稱一個沒辦法判定的變化編號。段落標記會在結尾多加一個 `" [2]"`（例如 `"Intro (Major) [2]"`）,讓兩份容器的內容在定序軟體裡看得出來彼此有別。

`--sra` CLI 功能把第二份容器的兩個 Fill slot 分別命名為 `FillInE`／`Break`,是比照 `.STY` 格式自己的 `Fill AB`／`Fill In BA`（「Break」）段落類推而來——只是該功能自己取的命名方便,不是 Roland 官方名稱。


每個 track（`[address, address+length)` 這段 byte）都是一連串 6-byte 的 record：

```
[ delta ][ b1 ][ tag ][ b3 ][ b4 ][ b5 ]
```

> **這份文件裡最重要的一件事：** 一筆 record 的 `delta` 定位的是**下一筆** record,不是它自己——下面這條說明務必看清楚,很容易搞反方向。

- **`delta`** 如果直覺解讀成「距離上一筆 record 經過的 tick 數」,其實會差一筆:一筆 record 自己的 delta,並不是用來定位「它自己」的 payload——而是「在下一筆 record 生效之前」要撐住的時間長度。所以一筆 record 必須用「它之前所有 record 累加起來」的 tick 數來定位（自己的 delta 還沒加進去）;等定位完之後,才把自己的 delta（以及緊接在後面的一串 `0x80` 填充 record）加進去,推進時鐘給接下來的 record 用——`0x80` 填充 record 雖然自己沒有 payload,但一樣要推進時鐘。一個位元組只能表示 0-255,所以兩個真實事件之間如果間隔 255 tick 以上,就會拆成一串 `0x80` 填充 record,緊接在「造成這個向前間隔」的那個真實事件後面：能用幾個 255 就用幾個,最後一筆才是餘數（如果間隔剛好是 255 的整數倍,最後一筆還是用 255,不會補一筆 0）。把這個順序搞反,單一個小間隔看起來完全沒事,但只要 track 裡任何地方出現一次 255 tick 以上的間隔,後面所有事件的時間就會全部跟著漂移。**每一筆 record 都要累加 delta,不只是音符**——Control Change 跟 Pitch Bend 常常是一長串跟音符交錯出現、貫穿整個 track（例如 Modulation Wheel 漸強漸弱、或 Pitch Bend 滑音）,不是只有開頭幾筆而已。

- **`tag`**（第 3 個 byte）在同一個 track 裡每筆 record 都保持不變（終止符除外——見下文）,數值等於從 address table index 推導出的 `part`。

- **若 `b1 < 0x80`：一筆 NOTE record。**
  - `b1` ＝ MIDI 音符編號（0-127）。
  - `b3` ＝ velocity（0-127）,只有「真正開啟這個音符」的那筆 record 才有意義（見下面的延續機制）。
  - `b5` ＝ gate 長度,單一 record 內是 0-255——但見下文,一個音符的真實長度可能超過這個範圍。
  - `b4` 的 bit `0x80`（「延續」標記）：如果一個音符真正的 gate 超過 255 tick,就會拆成一串「同一個音符編號」的 record 鏈：除了最後一筆,每一筆的 `b5` 都是 255（飽和值,「至少這麼長,後面還有」）;鏈結最後一筆才會給出真正、非 255 的 `b5` 剩餘值。bit `0x80` 設定就代表 `b5==255`,反之亦然,所以這個 bit 跟該條件完全等價、多餘——解碼器只需要針對每個音符編號追蹤「目前是否處於開啟狀態」（上一筆看到的 `b5` 是不是 255）：只要開啟中,後面任何一筆同音符編號的 record（不管它自己的欄位是什麼）都是在延續或結束它;如果該音符編號目前沒有開啟中,就一律當作新音符。延續 record 自己的 `b3` **不是**有意義的 velocity（它會變來變去,而這條鏈真正的 velocity 從一開始那筆就固定不變了）,必須直接忽略,不能拿去 clamp 後保留。參考實作：`stl_note_t.gate` 已經是還原後的總長度。
  - `b4` 的 bit `0x40` 跟 `0x08` 在 head 跟延續 record 上都可能出現,跟 bit `0x80` 互相獨立,尚未解讀。

- **`b1` 其他情況的分派**：

  | `b1` | 意義 | 欄位 |
  |---|---|---|
  | `0x8F` | Track 結束標記 | `tag`/`b3`/`b4`/`b5` 不可信,必須忽略 |
  | `0xE5` | Program Change | `b4` ＝ 樂器編號（已用 GM 驗證）。不保證是 track 第一筆,也不保證每個 track 剛好一筆——是演奏中途換樂器,像音符一樣帶時間戳記（見〈[MIDI 輸出的軌道排列方式](#midi-輸出的軌道排列方式)〉）。`b3` 是一個小數值（觀察到 2、3、4）,不轉換成任何東西,意義未解（見〈[信心等級總表](#信心等級總表)〉） |
  | `0xE6` | Control Change | `b4` ＝ CC 編號,`b5` ＝ 數值——包含長時間平滑漸變的曲線（真實演奏時的即時控制曲線,不只是初始音色設定） |
  | `0xEB` | Pitch Bend | `b4` ＝ LSB,`b5` ＝ 標準 14-bit 數值的 MSB（0-16383,置中 8192）;`b3` 沒用到。很常見 |
  | `0xEA` | NRPN | `b3` ＝ MSB,`b4` ＝ LSB,`b5` ＝ data 數值。很罕見;有辨識出來（會把它的 delta 累加進去）但不會轉換成任何輸出事件,因為不知道它控制的是哪個參數 |
  | `0x80` | delta 延續填充值 | 其餘欄位恆為 0。不是它自己的事件、不產生輸出,但它的 delta 一定要被累加,才能讓後面每一筆 record 的時間位置維持正確（見上面的 `delta` 說明與〔信心程度總表〕(#信心程度總表)） |
  | `0x8A` | Adaptive Chord Voicing（ACV） | `b3`/`b4`/`b5` 恆為 `0`/`0x80`/`0x80`。是一個真實、有名字的訊息類型,不是填充值,但資料內容未解讀,所以不會轉換成任何 MIDI 輸出;跟前面幾種「辨識了但不轉換」的情況不同,**讀取器**依然會把每一筆出現都記錄下來（原始 `b3`/`b4`/`b5`,帶時間戳記）。因為三個 payload byte 都是常數,不可能有任何一個欄位當作區分事件實例的旗標——任何意義只能來自事件本身的存在,不是某個數值。這個事件的行為比較像「track 層級的宣告」:每一次出現都落在自己 track 的 tick 0,而且同一段落的三種和弦副本之間「有沒有 ACV」是一致的。有 ACV 的 track,音符握持時間明顯比沒有的長,跟這個名稱暗示的「長按和弦／pad 類演奏段落」吻合——這是關聯,不是解讀出來的確切意義 |
  | 其他任何 `b1 ≥ 0x80` |（未觀察到） | 退回到：`b3==3` 就當 Program Change,否則當 Control Change |

### Tempo

Offset 20-21（見〈[檔案 Header](#檔案-header-byte-0-57)〉）是一個 big-endian 16-bit 除數 `D`；`tempo_bpm = round(500000 / D)`,算出的範圍大約是 55-212 BPM。參考轉換器直接使用這個值（`stl_tempo_bpm()`）。

### Tick / division

參考轉換器輸出的 SMF 用 **120 PPQN** 的 division（`STL_PPQN`）,直接把 record 裡原始的 `delta`/`gate` 數值當成同一個單位使用（1:1,不做縮放）。

## MIDI 輸出的軌道排列方式

原始格式本質上是一堆互斥、給現場演奏即時切換用的 pattern 資料庫,不是一首線性歌曲。參考轉換器（`stl_to_smf()`）不會照物理上的（聲部,段落,和弦,basic/advanced）組合各自產生一個 track,而是把整份 style 攤平成一個線性「走過一遍」的 demo：

- **每個有實際資料的聲部一個 MIDI track**（最多 8 個：Drums、Bass、Ac1-Ac6,官方名稱是 Backing drums/Backing bass/Backing 1~Backing 6,見上文),外加一個開頭的 meta track（tempo/拍號/名稱,以及每個段落開始處的一個 Marker）。整份檔案裡完全沒資料的聲部,不會產生 track。
- 每一種 `(basic/advanced, chord, arrangement)` 組合,只要有任何一個聲部有實際資料,就當作一個**段落（segment）**,依照這個由外而內的固定順序放上同一條共用時間軸：`basic, advanced` × `Major, minor, seventh` × `Intro, Original, Fill→Variation, Variation, Fill→Original, Ending`(跳過代碼 3、6——也就是「Variation2」/「Fill→Variation2」,每個範例檔案都是 2-variation 格式,這兩個代碼底下完全沒有資料)——也就是先完整跑完一遍 basic/Major 的 Intro→...→Ending,再完整跑一遍 basic/minor,再 basic/7th,接著才是 advanced 版本依同樣的和弦順序各跑一遍。這個段落順序(不是 arrangement_code 的數字順序——數字順序會把兩個 Fill 段落順序搞反)來自 Roland 官方的「Style Converter」工具說明書,文件裡明講原始 SMF 素材就是照這個順序錄製的。若某個組合在所有聲部裡都完全沒資料,就整個跳過,不留空隙。
- 每個段落的長度,取「有貢獻資料的聲部裡,`declared_bars` 最大的那個」,所以每個段落一定精準對齊到整數小節（固定 480-tick 單位的倍數),各聲部彼此之間段落與段落的對齊也不會跑掉——即使某個聲部在某些段落完全沒資料、track 裡有一段安靜。
- 如果某個聲部自己的 `declared_bars` 比段落長度短,它就只把自己記錄的內容播**一次**,然後在段落剩下的時間裡保持安靜。**不會**重複播放去填滿段落:這種聲部的音符內容本來就常常超出自己宣告的長度,強行重複會讓每一輪的開頭跟上一輪還沒結束的殘響互相碰撞。
- 每個有貢獻資料的聲部,它的 Program Change／Control Change／Pitch Bend 事件,都會放在段落裡它自己原本記錄的時間點上（跟音符一樣),不是整批塞在段落開頭——因為原始資料常常把它們跟音符交錯在一起。只有當樂器編號真的跟這個聲部前面任何一個段落設定的不一樣時,才會實際寫出 Program Change,避免重複。
- Channel 指派是固定的,不是啟發式猜測：Drums 永遠是 channel 10;其他每個聲部各自固定一個 channel。

## 信心等級總表

| 等級 | 欄位 |
|---|---|
| **高** | 六種 arrangement 段落的播放順序（`Intro, Original, Fill→Variation, Variation, Fill→Original, Ending`）,以及 Ac1-Ac6 聲部的官方名稱（`Backing 1`~`Backing 6`）。兩者都來自 Roland 官方的「Style Converter」工具說明書,是第一方來源,不是逆向工程推論。 |
| **高** | 384-slot address/length table 的版面配置,以及其 index 的 part／arrangement／chord-type 分解方式。 |
| **高** | 音符編號、Program Change、Control Change、Pitch Bend 的語意,以及完整的 `b1` 事件類型分派。 |
| **高** | offset 1594 的宣告長度表：低位元組＝`2×小節數−1`,單位是固定 480 tick,與檔案自己的拍號無關。 |
| **高** | `b4` bit `0x80` 延續機制,以及合併後的音符 gate／velocity。bit `0x80` 設定就代表 `b5==255`,反之亦然。 |
| **高** | `delta` 是每一筆 record 都要累加的,不只是音符——Control Change 跟 Pitch Bend 常常跟音符交錯貫穿整個 track,丟掉它們的 delta 會讓後面每個音符的時間都漂移。 |
| **高** | 一筆 record 自己的 delta 定位的是**下一筆** record,不是它自己:必須先用「它之前所有 record 累加起來」的 tick 數定位這一筆,之後才把它自己的 delta（以及緊接在後面的 `0x80` 填充鏈）加進去。搞反的話,只要 track 裡出現一次 255 tick 以上的間隔,後面所有事件就會跟著漂移。 |
| **高** | offset 20-21 的 tempo 公式：`tempo_bpm = round(500000 / 除數)`,除數為 big-endian。 |
| **高** | 一個聲部的 `declared_bars` 只要比段落短,就該只播一次、然後在段落剩下的時間裡保持安靜,**不**該重複播放去填滿段落。 |
| **高** | 緊接在第一份容器之後的第二份完整 384-slot 容器（見〈[第二份子容器](#第二份子容器4-variation-style)〉）,就是 4-variation style 存放另外兩種變化的方式,不是發明了新的檔案結構。 |
| **中** | arrangement 代碼 3 跟 6 作為「Variation2」／「Fill→Variation2」。這兩個代碼底下若有資料,都跟 Variation／Fill→Variation 完全相同——與名稱一致,但從未在單一容器內存放過真正獨立的內容。 |
| **中** | `b1 == 0x8A` 是一個真實、有名字的「Adaptive Chord Voicing」訊息類型,不是填充值。它的資料內容未解讀,所以不會轉換成任何 MIDI 輸出;讀取器依然把每一筆原樣記錄下來,不丟棄。 |
| **低** | 「VARIATION 1-4」編號如何對應到（容器, Basic/Advanced）的組合;以及第二份容器裡的 Fill 類型內容是否代表真正的另一種 Fill 變化。 |
| **低** | 宣告長度表的 high byte、header 欄位 18/19、`b4` 的 bit `0x40`／`0x08`（跟 `0x80` 延續位元互相獨立）、Program Change record 的 `b3` 欄位,以及 NRPN 對應的實際參數。 |

請把任何基於這份規格做出來的轉換結果,當作 best-effort 的近似值,而不是保證忠實重現原始演奏資料的結果。

## ACV（`0x8A`）→ SRA `GCV`（`CC 110`）

由於 `.STL` 的 ACV（`0x8A`）僅能提供「有／無」二元資訊，因此 `stl.c` 透過編譯期巨集 `STL_SUSTAIN_TRANSITION_MODE` 決定 `acv_count > 0` 時輸出的持續音過渡方式：

| `acv_count` | `CC 110` (GCV) | 引擎行為 |
|---|---|---|
| `0` | `0` | 非持續音 |
| `> 0`（預設） | `127`（`MIDI_CC_SRA_GCV_ON`） | 持續音，**重新發音** |
| `> 0`（可切換） | `64`（`MIDI_CC_SRA_GCV_HOLD`） | 持續音，**同音保留** |

## 參考實作

- `libsracore/stl.h` / `libsracore/stl.c`——C99 的讀取器與轉換到 `smf_t`／`.mid` 的轉換器。
- `libsracore/smf.h` / `libsracore/smf.c`——輸出所使用的獨立 SMF 1.0 讀寫器。

## 感謝清單

沒有以下這些,這份格式說明不會存在。作者在此致謝。

- **Peter 對 `.STL` 格式的分析**,發表於
  <https://peterjazz.com/blognew/2018/03/11/ak47m-project-part-4/>。
- **`stl_analyser.py`**,由 **karri** 提供於
  <https://www.keyboardforums.com/threads/can-you-use-roland-styles-on-pc.31080/page-2>。
- **`RP-001_v1-0_Standard_MIDI_Files_Specification_96-1-4.pdf`**——MMA 的
  「Standard MIDI Files 1.0」規格書,轉換結果即依此寫出。
