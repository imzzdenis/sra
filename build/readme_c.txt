==========================================================================
***Software-based Real-time Arranger Version 4.34***
............................12-18-2026 by ZZ-Denis @ NazoMusic
==========================================================================

版權聲明:
    本專案所有程式遵循AGPLv3（GNU Affero General Public License 第3版）。

軟硬體需求:
    (1) WINDOWS/Linux作業系統.
    (2) MIDI IN/OUT 裝置.
    (3) MIDI 鍵盤或 MIDI 控制器.

SRA簡介:
    (1)完整支援節奏檔案 Intro / Main / FillIn / Ending 每類各四種(A/B/C/D)
       及 Break 區段與相關控制方式, 並具備自動候補機制.
    (2)支援無頭模式(Headless)使用: 可透過 sra.ini(Linux) / srawin.ini
       (Windows) 自動套用裝置與參數啟動, Linux 版並支援無終端機背景執行.
    (3)支援獨立第二組 MIDI CTRL 控制輸入裝置與 ctrl.cfg 對應: 可將外部
       MIDI 控制器或鍵盤按鍵對應至 SRA 指令, 專屬控制裝置完全不發出聲音.
    (4)提供即時性智慧型伴奏功能(模擬一般現場伴奏琴).
    (5)可切分(Split)鍵盤成左右鍵兩區域(Lower Channel + Upper Channel).
    (6)【可直接讀取市售節奏檔】—— Roland 的 .STL 與 YAMAHA 的 .STY / .PRS,
       不需任何轉檔步驟, 也不會產生中間檔案.
       節奏檔也可以自行製作成 SMF(MIDI Format 0), 有兩種排版:
           format A  原本的 styleN.mid 設計. 五個參數(Tempo/Beat/IL/ML/EL)
                     藏在 Note On 的力度裡, 持續型音色固定是 Acc3/Acc4(重新
                     發音) 與 Acc5/Acc6(同音保留).
           format B  自我描述的格式. 檔頭明確記載真正的 BPM、拍號的分母、
                     以及 18 個區段各自的小節數; 每個聲部也自己宣告
                     要不要被當成持續型音色.
       (不能讀取SMF1格式)
    (7)【可把 STL/STY 轉成「歌曲化的 MIDI 檔」】—— 這是本專案的特色.
       stl2mid / sty2mid --sra 2 會把 .STL 或 .STY 攤平成一首連續的示範曲:
       每一種和弦、每一個區段依序接在一起, 可以直接用任何播放器或 DAW 試聽.
       而這個檔案本身就是可直接使用的 format B 節奏檔 —— 試聽與安裝是同一個步驟.
    (8)完全以MIDI鍵盤控制, 不需依靠電腦鍵盤.
   *(9)SRA目錄下的sra_init.hex檔案, 可存MIDI-Message, 以供初始化.

SRA視窗參數:
[W][X] MIDI Channel:     您鍵盤回授的Channel.
[O] CTRL Offset:         指令鍵區(見後文)的位移, {-2, -1, 0, +1, +2}
                         若你的琴鍵有 88 鍵可使用 +1, 或使用 +2 直接讓鍵盤
                         全區域可彈(不做控制).
                         若你的琴鍵少於 61 鍵, 可使用 -1 (49 鍵) 或 -2 (37 鍵).
[R][V] Split Key:        左右手分鍵點 MIDI 音高 (1..127, 預設 60 = C4,
                         小於此鍵進入左手和弦, 大於等於為右手旋律).
[T][B] MIDI CTRL:        選擇選配的第二組 MIDI 控制輸入裝置.

SRA MIDI鍵盤指令區介紹:
    **[C4是中央C]**

    C7(Shift，如同電腦鍵盤shift的用途)
    B6(Fill to Original)
    A6(Fill to Variation)
    Bb6(Start)
    Ab6(Intro/Ending；演奏中連按兩次同鍵改預約 Intro，再按切回 Ending)
        Shift+F#6(Fade Out)
        Shift+Eb6(Tempo+)
        Shift+C#6(Tempo-)
        Shift+G6(Change Mode)
        Shift+F6(S/W M.Bass)
        Shift+E6(S/W Acc.)
        Shift+D6(S/W Acc.Bass)
        Shift+C6(S/W Drum)
    Shift+B6(To Original)
    Shift+A6(To Variation)
    Shift+Bb6(Sync Start)
   *Shift+Ab6(Function)
   □特別的Shift+Ab6(Function)功能:
        當節奏不起動時按下此兩複合鍵, 系統進入Function
   特別功能, 此時每個單鍵都對應一個節奏檔的開啟(除
   Shift, Tempo+, Tempo-, Intro/Ending, Fadeout, Start 以外).
   EX: Shift+Ab6+C2    載入style36.mid節奏檔.
   EX: Shift+Ab6+C#2    載入style37.mid節奏檔.
                       .
                       .
                       .
                       .
   EX: Shift+Ab6+Intro/Ending  傳送Clock(Start/Stop)的開關/Reset
   EX: Shift+Ab6+Start   上鍵盤的八度移位.
   EX: Shift+Ab6+Fadeout 下鍵盤的八度移位.
   EX: Shift+Ab6+Tempo+  Transpose+
   EX: Shift+Ab6+Tempo-  Transpose-
   EX: Shift+Ab6+Shift   On Bass 開關切換.

4.34版新增功能:
* libsracore 升級至 1.18 版:
  - 修正 sty.c 與 smf.c 的 .STY/.PRS Format B 轉換：在 --sra 1/2 模式下先於 tick 0 寫入 "SRA" metadata 並將 Setup 事件時間歸零，且在 sty_to_smf_sra1() 與 smf_to_format0() 保留結尾 SMF_META_END_OF_TRACK 對齊，修正結尾靜音小節造成載入失敗。
  - 放寬 sracore_style.c 的 Format B 載入檢查：Fill A/B 允許大於 1 小節（執行期仍播第 1 小節後切回 Main）；若基礎區段 Intro A / Main A / Fill A / Ending A 為 0，則自動補為空白 1 小節並維持 B/C/D 原有退回機制。
* 更新 Error(3) 與 Error(5) 錯誤碼說明。

4.33版新增功能:
* libsracore 升級至 1.17 版:
  - Main 或 Fill-In 演奏中連按兩次同一個 Intro/Ending A..D 鍵可改為預約下一小節進入 Intro（再按一次切回 Ending）。

4.32版新增功能:
* libsracore 升級至 1.16 版:
  - 修正 sra_dump_sty() 在接近拍格邊界切換和弦類型 (chord_k) 時的串流不同步問題，新增 active_chord_k 追蹤並於 sra_count_note()、SRA_CMD_START、小節邊界與載入節奏時同步。

4.31版新增功能:
* libsracore 升級至 1.15 版:
  - 將 sty.c 的 STY_FILTER_MEGAVOICE_NOISE 預設值改為 1，預設自動過濾 MegaVoice (Bank MSB == 8) 高音觸發鍵 (>= 84)。
* 補齊 doc/LIBSRACORE.md 與 doc/LIBSRACORE_C.md 的 SraStatus.on_bass、SRA_CMD_TOGGLE_ON_BASS (共 38 個指令) 與播放中 SRA_CMD_SYNC_START 說明。

4.30版新增功能:
* libsracore 升級至 1.14 版:
  - 新增和弦切換重觸發力度縮放與常用強弱拍百分比表 (含 ACC/ACCBASS 補償比例與最低力度下限保護)。
  - 修正 sty_filter_note()，將 .STY 非 C 原調和弦統一轉為 C 根音 (0) 模板。
  - 新增 CC 111 (NTR) 與 CC 112 (High Key) 支援 (sty2mid 小節頭寫入、--gcv 新增 HKey 欄、即時引擎依 NTR/High Key 移調折返，並於 MIDI OUT 過濾)。
  - 播放中按 SYNC 改為清除和弦並切斷發聲中的 ACC/ACCBASS，鼓組與區段流程持續。
  - 新增 On Bass 開關切換 (SRA_CMD_TOGGLE_ON_BASS；Function 模式 Shift+Ab6 + Shift 改為切換 On Bass)。
  - 新增編譯期開關 SRA_STYLE_LOAD_BACKUP (預設 1) 與 STY_FILTER_MEGAVOICE_NOISE (預設 1)。
  - 新增外層自訂和弦辨識 Hook (on_chord_detect 回呼、sracore_set_chord() 與公開 ChordTypeId)。

4.26版新增功能:
* libsracore 升級至 1.13 版:
  - Format B 允許 Fill B (slot 4) 為 0 缺省，並自動回退至 Fill A (slot 2)。
  - 新增外部設定左右手分鍵點 API (sracore_set_split_point() / sracore_get_split_point()，範圍 1..127，預設 60)。
* 新增設定畫面 Split Key 與按鍵配置調整:
  - Linux / Windows 設定畫面新增 [R][V] Split Key (1..127，預設 60，可於 sra.ini/srawin.ini 以 split_point 儲存)，原 MIDI CTRL 改由 [T][B] 切換。

4.25版新增功能:
* libsracore 升級至 1.12 版:
  - 於 smf.h 新增 SRA1_MAIN_LCM 編譯期開關 (預設 1)，可切換是否進行跨 Main A/B/C/D 的全域 LCM 對齊 (1: 維持全域對齊；0: 各 Main 保留各自小節長度)。
  - 引擎支援 Main A 與 Main B 長度不同以及缺少 Main B (自動回退至 Main A) 的節奏，並在切換 Original / Variation 時安全更新小節長度與重置 session_time。

4.24版新增功能:
    (1)修正 Intro/Ending 播放中預約 Main A~D 的切換時機(libsracore 1.11):
       在 Intro/Ending 期間按 Main A~D 不會打斷原段, 會等 Intro 完整播完後
       才進入預約的 Main(或等 Ending 完整播完停止).
    (2)修正 Ending 播放中改按其他 Ending 未緩衝問題(libsracore 1.11): 改以
       pending_ending_slot 緩衝, 待下一小節開頭再切換, 不再於當小節中途跳變.

4.23版新增功能:
    (1)修正演奏中熱切換新節奏漏送舊音 Note Off 問題(libsracore 1.10):
       載入新節奏前先保留原發聲表並送出舊音 Note Off, 避免切換後殘留卡音.
    (2)修正 Ending 播放中切換其他 Ending 區段行為(libsracore 1.10): 播放
       Ending 期間改按其他 Ending 改為於下一小節開頭切換(含最後一小節),
       重按同一個 Ending 則忽略不重頭播放.

4.22版新增功能:
    (1)修正 .STY/.PRS Main/Fill 區段無 CASM 條目伴奏軌未轉調誤鳴問題
       (sty2mid / .STY, libsracore 1.9): 依 Yamaha CASM 規範, Main/Fill
       中未列入 CASM Ctab/Ctb2 的非鼓組伴奏軌改為靜音(保留 Intro/Ending
       與鼓組音軌).
    (2)強化 sty2mid --gcv 與 stl2mid --gcv 報表: sty2mid --gcv 新增顯示
       (SFF1)/(SFF2), 改以 Root/Chord/Mute (Mm7) 取代 HiKey/NoteLo/NoteHi,
       並於無 CASM 列標示原軌音符數與靜音/放行狀態; 兩者尾註同步更新為完整
       18 區段載入說明.

4.21版新增功能:
    (1)三段式 GCV (CC 110) 與換和弦「同音保留」機制(libsracore 1.9):
       0..42 為非持續音、43..84 為同音保留(相同實際音高不斷音)、
       85..127 為重新發音.
    (2)Yamaha .STY/.PRS CASM RTR 對應三段式 GCV(sty2mid / .STY):
       RTR 0x01/0x02(Pitch shift) 輸出 64(同音保留)、0x03/0x04(Retrigger)
       輸出 127(重新發音)、0x00(Stop) 輸出 0, 並同步更新 --gcv 報表.
    (3)Format A 新增 Acc5/Acc6 持續音(同音保留)與 stl2mid 過渡巨集:
       Format A 中 Acc3/Acc4 維持重新發音、Acc5/Acc6 改為同音保留;
       stl.c 新增 STL_SUSTAIN_TRANSITION_MODE(預設 127) 並更新 --gcv 報表.
    (4)修正樂風結尾 0xFF 哨兵誤停節奏問題(libsracore 1.9):
       當最後區段(例如七和弦 Break)未滿一小節長度時, 遇到 0xFF 不再直接停止,
       改為走完該小節後依狀態機正常切回 Main.

4.20版新增功能:
    (1)完整支援 18 區段切換、Break 與通用候補機制: 完整支援 Intro A~D、
       Main A~D、FillIn A~D 及 Break 指令, 依區段實際存在狀態自動候補
       (MainC→A、MainD→B、FillC→A、FillD→B、Intro/Ending D→C→B→A),
       並新增 SRA_CMD_TOGGLE_FILL_SWITCH.
    (2)獨立第二組 MIDI CTRL 控制輸入裝置: 支援 [R/V] 選擇 MIDI CTRL
       (預設 none)、sracore_midi_ctrl_in() 及 ctrl.cfg 獨立的
       CTRL_SRA_CMD_* 規則(範例置於 config/ 目錄).
    (3)INI 自動啟動與 Linux 真無頭模式: 支援 sra.ini / srawin.ini 自動套用
       設定與 [F] SAVE & START 存檔啟動, 互動畫面提供 2 秒按任意鍵修改,
       Linux 支援無終端機背景執行與 Ctrl+C / SIGTERM 安全結束.
    (4)libsracore 1.8 API 強化: sracore_init() 與載入 style0.* 解耦、
       新增 sracore_get_status() 狀態快照、sra_reset() 16 聲道 CC #123
       止音, 以及第一拍 on_beat / SRA_CMD_QUIT 無縫交棒保護
       (詳見 doc/LIBSRACORE_C.md).
    (5)CTRL Offset 擴充為 {-2, -1, 0, +1, +2} 並調整 Windows 視窗版面.

4.13版新增功能:
    (1)依解析度縮放的和弦掃描週期: 改用 clock_div 依節奏檔解析度等比縮放
       (如 120 PPQN 為 5 ticks, 480 PPQN 為 20 ticks), 不再固定為 5 ticks.
    (2)拍內格線延緩切換伴奏和弦: 辨識與和弦顯示維持即時, 實際伴奏換音
       對齊拍內細分格線觸發(支援 SRA_CHORD_GRID_DIVISOR 除數, 預設為 2),
       可吸收手按和弦的時間差並對齊拍點; 停止狀態下 Sync Start 維持立即觸發.

4.12版新增功能:
    (1)完整載入 format B 18 區段與自動填充: 載入全部 18 區段; 若第 7~12
       區段(IntroB/MainC/FillInC/MainD/FillInD/EndingB)任一長度為 0,
       會先自動以第 1~6 區段(IntroA~EndingA)對應資料填充後再行驗證.
    (2)前端顯示拍號與目前節拍: 畫面依序顯示「和弦、拍號、Tempo、目前節拍」
       (例如 @.. / .@. / ..@, 停止時清空), libsracore 同步提供對應回呼與查詢.
    (3)外部指令控制與 ctrl.cfg MIDI-IN 設定: 新增外部指令 API 及 ctrl.cfg
       設定檔, 可將 MIDI IN 的 NoteOn/NoteOff/CC 事件對應至 SRA 指令
       (含 SET_TEMPO 與 FUNC_MODE_ON/OFF), 符合時執行指令且不發出聲音.
    (4)記憶體資料流載入樂風: 新增 sracore_load_style_memory(), 可直接從
       記憶體緩衝區載入 .mid / .stl / .sty(.prs) 節奏資料.
    (5)MIDI 輸出重複過濾與 GCV 過濾: 自動略過重複的 PC / Pitch Bend / CC
       與冗餘的 NoteOff 輸出, 並無條件濾除內部 GCV CC (CC 110).

4.11版修正:
    (1)段落切換會清空持續音. 在Intro/Main/FillIn/Ending之間切換時, 前一個
       段落的持續音不會再繼續響在新段落底下.
    (2)重複觸發同一個和弦不會再多出長音. 連續重按同一個和弦時, 可能會留下
       一個屬於其他段落的音持續發聲.
    (3)含有長休止的節奏檔可正確載入. 6144 tick以上的休止會寫成兩個位元組的
       delta time, 其第一個位元組可能被誤判為控制器訊息, 導致載入失敗.

4.10版新增功能:
    (1)引擎可直接讀取.STL與.STY/.PRS節奏檔. 把styleN.stl或styleN.sty放到
       執行檔旁邊即可播放; 轉換過程完全在記憶體中進行, 不會產生中間檔案.
    (2)隨附兩個轉換工具: stl2mid 與 sty2mid. 它們的 --sra 2 階段會輸出一個
       「歌曲化」的MIDI檔, 可直接用任何播放器或DAW試聽 —— 而這個檔案本身
       就是可直接使用的SRA format B節奏檔, 試聽與安裝是同一個步驟.
    (3)format B 可逐Channel指定持續音: 哪些伴奏聲部要當成持續型音色
       (如Strings)改由節奏檔自己決定, 不再固定是Acc3/Acc4.
    (4)參數範圍放寬: 兩種格式皆可到每小節18拍、每段24小節.

節奏檔的來源與載入順序:
    SRA依編號尋找節奏檔, 取「第一個存在的檔案」:
        1. styleN.mid               標準MIDI檔, format A或format B, 自動判斷.
        2. styleN.stl               Roland的.STL節奏檔.
        3. styleN.sty / styleN.prs  .STY / .PRS節奏檔.

    副檔名大小寫皆可 (.MID .STL .STY .PRS).
    節奏檔必須放入SRA程式所在目錄中. (例如C:\NazoMusic-SRA\)
    檔名為style0至style127, 每個編號對應一個鍵, 以前述的Function模式載入.

    .mid檔會先判斷是否為format B(特徵碼很強, 見後文), 不符合才判斷format A.

轉換工具 —— stl2mid 與 sty2mid:
    stl2mid [--sra [stage]] [--gcv] <input.STL>       <output.mid>
    sty2mid [--sra [stage]] [--gcv] <input.sty|.prs>  <output.mid>

    要用的是 --sra 2:
        stl2mid --sra 2 "MyStyle.STL" style36.mid
        sty2mid --sra 2 "MyStyle.prs" style37.mid

    輸出是單一個MIDI Format 0檔案, 播放起來是一首連續的示範曲 —— 每種和弦、
    每個區段依序接在一起 —— 所以可以先聽過再決定要不要用. 由於它同時帶有
    SRA自己的檔頭, 這個檔案可以「直接」當成format B節奏檔使用: 把它命名為
    styleN.mid 放到執行檔旁邊就好.

    (--sra 1 輸出的是帶有區段標記的多軌中間檔, 適合在DAW裡檢視節奏結構.
     兩個工具的副檔名都大小寫皆可.)

    --gcv 會在轉換結果旁邊多寫一份純文字的 GCV 明細, .mid 檔照常產生.
    明細的檔名是把輸出檔名的 .mid 換成 .gcv.txt:

        stl2mid --sra 2 --gcv "MyStyle.STL" style36.mid
            -> style36.mid + style36.gcv.txt

    內容是六個伴奏聲部 Acc1~Acc6 在每一個區段的「GCV 來源值的完整原始內容」,
    不是處理後的 on/off:
        .STL  每一筆 ACV 記錄的完整 6 bytes 與 tick
              (轉換器其實只問「這一軌有沒有 ACV 記錄」)
        .STY  整個 CASM Ctab/Ctb2 的 mid range 欄位 - RTR, NTR, NTT,
              High Key, Note Low/High Limit (轉換器其實只讀 RTR)

    想知道某個聲部「為什麼」被當成持續型音色, 或想確認來源屬性是否帶有比
    轉換器目前用到的更多資訊時, 用這個參數.

SRA format A —— 原本的styleN.mid排版:
    (1)以SMF0格式儲存, 可由style0.mid 至 style127.mid.
    (2)參數設定(參考style0.mid):
        節奏檔有五個參數 Tempo, Beat, IL, ML, EL.
       Tempo: 節奏初始速度, 請填入真正速度的1/2值. (10<=Tempo<=125)
       Beat:  即每小節有幾拍. EX: 4. (1<=Beat<=18)
       IL:    前奏所占的小節數 (1<=IL<=24)
      *ML:    一般節奏的小節數 (1<=ML<=24)
       EL:    尾奏所占的小節數 (1<=EL<=24)
       □請"依序"放入MIDI檔第一小節, 細節請使用DAW軟體或MIDI編輯器參考style0.mid檔的方式.
       □format A沒有拍號的分母欄位, 一律視為 x/4.
    (3)節奏由第二小節開始, 依序為:
       合絃(C)前奏 -> 合絃(C)原型節奏*ML -> 合絃(C)原型至變化型過門
           -> 合絃(C)變化型節奏*ML -> 合絃(C)變化型至原型過門
           -> 合絃(C)尾奏 ->
       合絃(Cm)前奏 -> 合絃(Cm)原型節奏*ML -> 合絃(Cm)原型至變化型過門
           -> 合絃(Cm)變化型節奏*ML -> 合絃(Cm)變化型至原型過門
           -> 合絃(Cm)尾奏 ->
       合絃(C7)前奏 -> 合絃(C7)原型節奏*ML -> 合絃(C7)原型至變化型過門
           -> 合絃(C7)變化型節奏*ML -> 合絃(C7)變化型至原型過門
           -> 合絃(C7)尾奏
    (4)每個節奏小節開始務必加上初始指令. EX: MIDI PATCH/BANK 設定.
    (5)Acc3~Acc6是持續音聲部(如Strings/Pad): 它們的音符會跨越小節線延續,
       並隨新和弦重新配音 —— Acc3/Acc4 為全部重新發音, Acc5/Acc6 為同音保留
       (相同實際音高不斷音). format A固定如此, 格式本身無從記載其他指定.

SRA format B —— 由 stl2mid / sty2mid --sra 2 產生:
    format B是自我描述的: 在tick 0有一個Sequencer-Specific meta event,
    記載真正的BPM速度(不是1/2值)、幾分音符為一拍(即拍號的分母, format A
    無法表達)、每小節幾拍, 以及18個節奏區段各自的小節數. 不需要從音符力度
    反推任何東西, 特徵碼也夠強, 判斷格式不會有歧義.

    18個區段分成三組、每組六段. 引擎播放的是「第2組」
    (IntroB、MainC、FillInC、MainD、FillInD、EndingB), 也就是轉換工具用來
    放置節奏檔進階/變化素材的那一組.

    持續音由節奏檔決定, 不是由Channel編號決定:
        format B帶有逐Channel的GCV(General Chord Voicing)標記. GCV為On的
        Channel會被當成持續音, Off則否. stl2mid的GCV來自來源.STL軌的ACV
        資料, sty2mid則來自CASM的Retrigger Rule —— 所以編曲機跟隨的是節奏檔
        作者真正的宣告, 而不是假設持續音一定放在Acc3~Acc6.
        只有Acc1~Acc6這六個伴奏聲部會參與; Acc.Bass、Drum、SubDrum上的GCV
        標記一律忽略, 因為它們有自己的配音規則.

節奏檔可用的MIDI Channel(兩種格式相同):
    節奏檔只能使用以下Channel.
       Ch2:  Acc.Bass (自動Bass)
       Ch5:  Acc1     (第一部)
       Ch6:  Acc2     (第二部)
       Ch7:  Acc3     (第三部, format A 持續音: 重新發音)
       Ch8:  Acc4     (第四部, format A 持續音: 重新發音)
       Ch9:  SubDrum  (第二鼓組)
       Ch10: Drum     (鼓聲)
       Ch12: Acc5     (第五部, format A 持續音: 同音保留)
       Ch13: Acc6     (第六部, format A 持續音: 同音保留)

問題與解答:

    1. 軟硬體都安裝完畢之後, 如何選節奏型態?
           基本上你安裝後只有一個節奏檔style0.mid, 當你執行SRA
       後就自動載入了. 如何開始呢? 如果是61-Key, 按最高音的 "降B"(Bb7)
       節奏就啟動了. 如果你要Sync START, "按住最高音(C8), 注意是按住喔~
       然後再按Bb7. 放掉後. 只要你一按和絃就啟動了. 和絃是用多指方式
       (三鍵感應), 可以辨認和弦轉位, 如C, C/G, C/D.... 除了和絃會顯示外,
       速度也會顯示在螢幕上.
           至於要變更節奏型態, 請先下載或自製節奏檔. 命名為style36.mid,
       style37.mid .... 如果你要載入style36.mid, 請按住Shift(C8),再
       按Ab7, 放掉之後, 系統就進入節奏選擇模式. 每個音對應一個節奏檔.
       C3(61-key的最低音)編號是36, 所以按一下C3載入style36.mid,
       若是按最低音的D3, 則載入style38.mid, 以此類推....
    2. 選節奏型態之後, 如何選速度?
           速度調整方法: 同樣按住最高音C(C8), 此鍵即為Shift, 配合其它
       鍵產生功能. 再按C#7或Eb7, 每按一下會加減速度1.

錯誤碼:
    Error(1)      找不到節奏檔
    Error(2)      節奏檔格式不合
    Error(3)      節奏檔參數範圍不合
    Error(4)      節奏檔包含無用的Channel控制
    Error(5)      節奏檔每小節沒有初始化或單一小節時間溢出
    Error(6)      節奏檔小節數不足
    Error(7)      節奏檔資料過大
    Error(888)    MIDI輸入設備錯誤
    Error(999)    MIDI輸出設備錯誤
	
專案定位與未來方向:
* libsracore 的 API 介面與控制架構已趨於完善（詳細請參閱 doc/LIBSRACORE_C.md 與
  doc/LIBSRACORE.md）；核心設計具備高度平台獨立性與低資源佔用特性，亦具有移植至
  嵌入式系統的潛力（如 ESP32-S3 2MB/4MB PSRAM 等平台），歡迎 fork 本專案實作 GUI
  或其他平台版本。
* 本專案重心將持續放在 libsracore 核心引擎的穩定與演進，不以桌面 UI 框架擴充
  （如 Qt、SDL、JACK 等）為目標；若需客製或調整介面，歡迎 fork 本專案自行延伸。
* 歡迎社群朋友分享與整理各款 MIDI 鍵盤／控制器的 ctrl.cfg 設定檔（空白範本可參考
  config/_blank.cfg），共同建立豐富的控制器對應庫，造福更多使用者。

*SRA可以搭配這些Soundfont使用：https://archive.org/details/SF_zzdenis
