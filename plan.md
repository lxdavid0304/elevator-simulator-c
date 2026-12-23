# Final Project B 實作計畫：12 層樓 3 台電梯中控模擬系統

> **專案路徑**：`C:\Users\super\.gemini\antigravity\scratch\final-project-b`  
> **目標語言與環境**：C11（跨平台支援：Windows MinGW-w64 GCC 15.2 + 內嵌 PDCurses 靜態連結；Linux / WSL / macOS + ncurses）  
> **對應講義**：《程式設計 Final Project B》（Slides 7–17）

---

## 1. 專案目標與架構總覽

本專案以 **引擎與介面分離（Headless Elevator Core + Curses UI）** 架構實作 12 層樓、3 台電梯的即時模擬與中控調度系統，並忠實還原講義第 12 頁之螢幕佈局（左側各樓層停留人數、中間排隊候梯乘客目標樓層、右側 3 台電梯即時升降與使用量）：

```text
final-project-b/
├── plan.md                 # 本實作與驗收計畫
├── CMakeLists.txt          # 跨平台建置設定（隔離第三方 PDCurses 與嚴格編譯警告）
├── third_party/
│   └── pdcurses/           # Windows 端 PDCurses (wincon) 原始碼靜態編譯（零外部 DLL 依賴）
├── src/
│   ├── main.c              # 程式進入點、CLI 參數解析、主迴圈（20ms 短切片輪詢）
│   ├── sim.h               # 大樓、乘客、電梯、中控與統計資料結構與公開 API
│   ├── sim.c               # 核心模擬引擎（乘客狀態機、電梯移動／開門、中控派車、不變量檢查）
│   ├── ui.h                # 終端機渲染與鍵盤互動介面
│   └── ui.c                # 12 層大樓畫面、3 座電梯井道、統計 HUD 與互動熱鍵
└── tests/
    └── test_elevator.c     # 核心規則、中控調度、邊界與防呆單元測試（標準 <assert.h>）
```

---

## 2. 需求規格與精確狀態機（對應講義 Slides 8–14）

### 2.1 大樓與樓層編碼（Slide 8）
- **樓層數**：`NUM_FLOORS = 12`，內部索引 `0 ~ 11` 對應顯示名稱：
  `1F, 2F, 3F, 4F, 5F, 6F, 7F, 8F, 9F, AF, BF, CF`。
- **樓層符號轉換函式**：`floor_to_char(int f)`（`0..8 -> '1'..'9'`，`9..11 -> 'A'..'C'`）與 `char_to_floor(int ch)`（支援 `'1'..'9'`、`'A'..'C'`、`'a'..'c'`，其餘回傳 `-1`）。
- **電梯數量與規格**：
  - `NUM_ELEVATORS = 3`（編號 `0, 1, 2`，初始全數停於 `1F` 待機）。
  - 單台最大載客量：`ELEVATOR_CAP = 10`（人數顯示為 `'0'..'9', 'A'`，`'A'` 代表 10 人）。
  - 移動速度：**每 `2` 個時間單位移動 `1` 層樓**（`MOVE_TICKS_PER_FLOOR = 2`）。

### 2.2 乘客生命週期與人數上限（Slides 9、13）
- **系統人數上限**：`MAX_PEOPLE = 150`（**明確採用「場上同時在場人數上限 `active_count < 150`」設計**，符合 Slide 14 即時按 `1~C` 與 `-` 互動且可長時間展示 Demo；若採「歷史累計總人數 150」則約 250 回合後整棟樓會永久清空，後續亦保留 CLI 選項 `--max-total <N>` 可選用，**啟用時僅限制 1F 自動生人累計上限，不擋手按 `1~C` 加人**，手按仍受場上 `active_count < 150` 保護）。
  - 每隔 1 個時間單位，若 `active_count < MAX_PEOPLE`，於 `1F` 隨機產生 `0 ~ 2` 人（數量夾限為 `min(spawn, MAX_PEOPLE - active_count)`，**絕不超過 150 人**）；當 `active_count >= 150` 時 `1F` 停止產生新人。
  - 新進入 `1F` 的乘客，隨機指派目標樓層 `dst_floor ∈ [1, 11]`（即 `2F ~ CF`），狀態為 `STATE_WAITING`，進入 `1F` 候梯佇列。
- **乘客三階段狀態機**：
  1. **`STATE_WAITING`（排隊候梯中）**：
     - 顯示於該樓層中間排隊區，字元為其目標樓層 `floor_to_char(dst_floor)`。
     - 於每回合電梯上下客結束後，對**仍留在佇列中未上車**的乘客執行 `cur_wait_ticks++`、`total_wait_ticks++`（當回合進場即上車者等待為 `0`，手算與統計最直覺）。
     - 上電梯瞬間：將 `cur_wait_ticks` 計入系統 `completed_wait_ticks` 並 `completed_rides++`，轉為 `STATE_IN_ELEVATOR`。
  2. **`STATE_IN_ELEVATOR`（搭乘電梯中）**：
     - 隨電梯移動（`cur_floor` 隨時與所屬 `elev->floor` 同步），到達 `dst_floor` 開門時下電梯：
       - 若 `dst_floor == 0`（`1F`）：**該乘客離開大樓消失**，立即釋放 `person_id`（`active_count--`、`exited_people++`）。
       - 若 `dst_floor > 0`（`2F ~ CF`）：進入 `STATE_DWELLING`，設定隨機停留時間 `dwell_remaining = 20 + rng_range(81)`（嚴格閉區間 `[20, 100]` 單位時間）。
  3. **`STATE_DWELLING`（樓層停留辦事中）**：
     - 顯示於該樓層左側區域，字元為當前所在樓層 `floor_to_char(cur_floor)`（對應 Slide 12 示意圖）。
     - 每回合 `dwell_remaining--`；倒數至 `0` 時離開該樓層，立即產生下一次搭梯需求：
       - **80% 機率**（`rng_range(100) < 80`）：`dst_floor = 0`（回 `1F`，到達後消失）。
       - **20% 機率**：前往 `2F ~ BF`（內部索引 `1..10`）且**嚴格不等於 `cur_floor`**，使用 $O(1)$ 無偏公式：
         - 若 `cur_floor == 11`（`CF`）：`dst_floor = 1 + rng_range(10)`（均勻落於 `2F ~ BF`）。
         - 若 `cur_floor ∈ [1, 10]`（`2F ~ BF`）：`r = rng_range(9); dst_floor = 1 + r + (1 + r >= cur_floor);`（嚴格排除 `cur_floor` 且其餘 9 層完全等機率）。
         - （另保留常數 `INTERFLOOR_MAX_FLOOR` 備註可擴展至 `CF`。）
       - 狀態轉回 `STATE_WAITING` 並加入當前樓層候梯佇列。

### 2.3 電梯停靠、上下客與使用量公式（Slides 10、11）
- **停靠條件（每當電梯到達或停駐於樓層 `f`）**：
  - 每次停靠前**必須先計算實際可上下客數 `potential_io`**，唯有 `potential_io > 0` 才允許開門（嚴格保證 `io_count >= 1`）。
  - 若車內有人欲於 `f` 下車 → **必須停靠開門**（即使 `MAINT_DRAINING` 亦正常卸客）。
  - 若車內無人於 `f` 下車，但 `f` 有人等電梯且 `maint_state == MAINT_NONE`：
    - 若電梯**已客滿（`count == 10`）** → **不停留載客，直接通過**（對應 Slide 10）。
    - 若未客滿且為「順向候客」或「電梯已空車抵達 `assigned_floor`（可依隊首決定方向）」→ 停靠開門載客。
    - **赴派單空車防方向衝突規則**：當空車（`count == 0`）正前往 `assigned_floor` 途中經過中間樓層時，若 `assigned_floor` 僅有逆向候客，則不順載「目的地超過 `assigned_floor`」的順向乘客；若車內有客且無法以現行方向服務 `assigned_floor`，立即釋放 `assigned_floor = -1` 讓中控改派他梯，徹底杜絕逆載與空開門。
- **開門停靠時間與精確無 Off-by-one 時間軸（純整數無條件進位）**：
  - 設本次停靠的**進出總人數** `io_count = alighted_count + boarded_count`（`io_count >= 1`）。
  - 計算公式：
    ```c
    int dwell = (io_count * 7 + 9) / 10; // 嚴格等價 ceil(io_count * 0.7)，避免 IEEE 754 10*0.7=7.0000001 進位錯誤
    if (dwell < 2) dwell = 2;            // 最少停留 2 個單位時間
    ```
  - 驗證範例：`io=1 → 2`、`io=2 → 2`、`io=3 → 3`、`io=4 → 3`、`io=5 → 4`、`io=10 → 7`、`io=20 → 14`。
  - **精確時間軸約定（徹底消滅 Off-by-one）**：
    - **情況 A（移動到達 `f` 後停靠）**：移動耗時 2 回合（Tick 1：`move_timer=1`，Tick 2：`move_timer=2` 抵達 `f`、計入使用量、重置 `move_timer=0`）。抵達當回合（步驟 5）立即完成**先下後上**（`passengers[]` 與 `wait_q[f]` 均採**單趟保序壓實 Shift-Left**，絕不用 Swap-Remove 破壞 FIFO 或漏卸客；若卸客後 `count == 0` 且原方向已無需求，於同一開門事件內立刻依本層 FIFO 隊首反轉 `dir` 再載客），設 `state = ELEV_DOOR_OPEN`、`door_timer = dwell`（當回合步驟 5 不再對該梯扣減 `door_timer`）。隨後 **Tick 3**（`door_timer: 2→1`）與 **Tick 4**（`door_timer: 1→0` 關門並判定下一狀態）合計精確停留 `2` 單位時間；**Tick 5~6** 再花 2 單位時間移至下一層。
    - **情況 B（原本 `ELEV_IDLE` 於 `f` 在步驟 4 被喚醒開門）**：步驟 4 立即執行上客並進入 `ELEV_DOOR_OPEN`，統一設 `door_timer = dwell`（**切勿減 1**），緊接著同回合（Tick `T`）的步驟 5 執行第 1 次開門倒數（`dwell → dwell - 1`，因 `dwell >= 2`，Tick `T` 結束時恆滿足 `door_timer >= 1`）；Tick `T + dwell - 1` 倒數歸 `0` 關門，合計精確停留 `dwell` 單位時間，無須額外旗標且與不變量完全一致。
    - 關門前（`door_timer > 0`）鎖定該次上下客以防開門無限延長；若同樓層後續又有新候客，由中控依剩餘候客決定派送其他可用電梯或於關門後處理。
- **移動與人樓使用量（Slide 11）**：
  - 電梯處於 `ELEV_MOVING` 時，每回合 `move_timer++`；當 `move_timer == 2` 時歸 `0`、`floor += dir`（同步更新所有車內乘客 `cur_floor = floor`），並立即累加使用量：
    ```c
    elev->usage += (uint64_t)(elev->count + 3) * 1ULL; // 每移動 1 層累加 (人數 + 3) * 1
    ```
  - **物理意義驗證**：空車（`count = 0`）移動 1 層累加 `3`，滿載（`count = 10`）移動 1 層累加 `13`，與 Slide 11「`(人數 + 3) * 樓層`，0 人也會有使用量」及 Slide 12 示意圖（`82 / 93 / 101`）完全吻合。

### 2.4 中控調度演算法（Slide 11）與防餓死保證
每回合固定順序：**`sim->tick++` → 1F 新生乘客 → 更新停留倒數 → 中控派車決策 → 更新 3 台電梯（開門倒數／移動／抵達上下客） → 累計剩餘候梯者等待時間 → 寫入趨勢紀錄**。

- **`wait_q[f]` 方向感知與 `assigned_floor` 生命週期**：
  - 單一樓層候梯佇列 `wait_q[f]` 維持嚴格 FIFO（上客與 `-` 移除皆採保序 Shift-Left 壓實），並提供 $O(W_f)$ 輔助查詢 `floor_has_up_wait(f)`（存在 `dst > f`）與 `floor_has_down_wait(f)`（存在 `dst < f`），徹底避免「上行電梯誤判可服務下行候客」的漏派或逆載 Bug。
  - `assigned_floor` **釋放規則**：一旦電梯 (1) 抵達 `assigned_floor` 開門、(2) 途中載滿 `count == 10`、(3) 進入維修狀態、或 (4) 目標樓層 `wait_count[assigned_floor] == 0`（不論因 `-` 殺光或**任一台他梯同回合把客接光**，皆統一呼叫 `release_assigned_floor(sim, f)`），立即清除 `assigned_floor = -1` 解除鎖定（空車且行駛中者同步轉 `ELEV_IDLE`）。
- **中控派車規則**：
  1. **1F 有人叫梯（`wait_count[0] > 0`）**：
     - 檢查目前是否已有「`maint_state == MAINT_NONE` 且 `assigned_floor == 0` 且未滿」的電梯；注意**已處於 `ELEV_DOOR_OPEN` 且門鎖定中之電梯不計入涵蓋**（避免 1F 剛開門上完人後又來新客，卻因舊梯尚未關門而不喚醒旁邊空閒梯）。
     - 若 `wait_count[0] > 0` 且尚無涵蓋電梯：
       - 優先從**已在 1F 且 `ELEV_IDLE` 且 `MAINT_NONE`** 的電梯中選擇 **`usage` 最小者**立刻開門載客（同 `usage` 取最小編號）；若該梯載滿 10 人後 `wait_count[0]` 仍 `> 0`，同回合可繼續喚醒下一台 1F `ELEV_IDLE` 電梯。
       - 若 1F 無 `ELEV_IDLE` 電梯，則從所有其他樓層的 `ELEV_IDLE`（`MAINT_NONE`）電梯中選擇 **`usage` 最小者**指派 `assigned_floor = 0` 前往 1F。
  2. **非 1F 樓層 `f ∈ [1, 11]` 有人叫梯（分「上行需求」與「下行需求」獨立檢查）**：
     - **涵蓋條件（嚴防假涵蓋）**：所有涵蓋判定必先滿足 `maint_state == MAINT_NONE` 與 `count < ELEVATOR_CAP`（排除 `MAINT_DRAINING` 與已客滿電梯）：
       - 對 `f` 的上行需求（`floor_has_up_wait(f)`）：僅當「已有電梯 `assigned_floor == f`」或「已有上行載客中（`dir == +1 && count > 0`）、`floor < f` 且**車內有乘客目的地 `>= f`**之電梯」時視為已涵蓋；否則從所有 `ELEV_IDLE`（`MAINT_NONE`）電梯中選出**距離 `|elev.floor - f|` 最近者**指派 `assigned_floor = f`（同距離取 `usage` 較小者，再取編號較小者；若距離為 `0` 即本層 `ELEV_IDLE`，則依情況 B 立即開門載客）。
       - 對 `f` 的下行需求（`floor_has_down_wait(f)`）：對稱判定「已有 `assigned_floor == f`」或「已有下行載客中（`dir == -1 && count > 0`）、`floor > f` 且**車內有乘客目的地 `<= f`**之電梯」；否則派最近 `ELEV_IDLE` 電梯前往。
     - **空車方向決定規則**：當空車（`count == 0`）於非 1F 樓層 `f` 啟動（含 `ELEV_IDLE` 原地喚醒、抵達 `assigned_floor`、或卸空最後一客後原地改向）時，一律以該層 **FIFO 隊首 `wait_q[f][0]` 的目標方向**（`dst > f ? +1 : -1`）作為本次行駛方向，確保隊首絕不餓死。
  3. **電梯內部移動策略（LOOK 演算法）**：
     - 車內有乘客時：維持方向 `dir` 前進，僅在同方向尚有「車內乘客目的地」或「（限 `MAINT_NONE`）同方向且未滿可載之樓層需求」時繼續前進；否則反轉方向 `dir = -dir`（且反轉瞬間若本層有新方向候客且 `MAINT_NONE` 則直接開門載客），並嚴格檢查邊界 `0 <= floor + dir < NUM_FLOORS`。
     - 車內無乘客時：若 `assigned_floor != -1` 且 `wait_count[assigned_floor] > 0`，朝 `assigned_floor` 前進；否則清除 `assigned_floor = -1` 轉為 `ELEV_IDLE`（`dir = 0, move_timer = 0`），由中控於下一拍立刻指派給剩餘未滿足樓層，確保全忙狀態釋放後絕不漏派、零餓死。

### 2.5 必須統計指標（Slide 11）
- **系統級累計欄位型別**：`total_wait_ticks`、`completed_wait_ticks`、`exited_total_wait_ticks`、`completed_rides`、`exited_people`、`carried_total` 一律採用 `uint64_t` 防止長跑溢位；其中 `elev->carried_total` 於**乘客上車瞬間**累加 `1`。
- **總等待時間（`total_wait_ticks`）**：累計系統中所有乘客花在排隊候梯的**歷史總單位時間**（HUD 同時即時顯示「歷史總等待 `total_wait_ticks`」、「已上車累計 `completed_wait_ticks`」與「當前排隊中累計」；若候梯者遭 `-` 移除，其先前已累計之等待保留於歷史總等待 `total_wait_ticks`，不計入 `completed_wait_ticks` 與 `completed_rides`）。
- **每人／每次平均等待時間（口徑精確定義）**：
  - **主要指標（每次搭梯平均等待時間）**：`avg_wait_per_ride = completed_rides > 0 ? (double)completed_wait_ticks / completed_rides : 0.0`（精確衡量每次按梯到上車的平均等待；`1~C` 新增乘客正常計入；若乘客在排隊中被 `-` 殺死則不計入 `completed_rides` 分母，避免扭曲已完成搭梯統計）。
  - **輔助指標（已完成離場人員總等待平均）**：`avg_wait_per_exited = exited_people > 0 ? (double)exited_total_wait_ticks / exited_people : 0.0`。
  - **嚴格防除零**（分母為 `0` 時顯示 `0.00`）。
- **每台電梯使用量**：即時顯示 `E1 / E2 / E3` 各自累積 `usage`（於井道車廂下方以固定 9 欄寬度顯示如 `|__82___|`, `|__93___|`, `|__101__|`, 同時於 HUD 摘要列顯示精確數值）。

### 2.6 講義加分互動功能（Slide 14「你也可以」）
- **按下 `1~9` 或 `A~C`（支援大小寫 `a~c`）**：
  - 若 `active_count < MAX_PEOPLE (150)`：立刻在該樓層新增 1 位**正在排隊要搭電梯的人**（狀態直接為 `STATE_WAITING`）：
    - 若在 `1F`：目標樓層隨機選 `2F ~ CF`。
    - 若在 `2F ~ CF`：與停留結束完全共用同一輔助函式 `pick_non_1f_dst(sim, cur_floor)`——80% 去 `1F`、20% 去 `2F ~ BF`（內部索引 `1..10` 且嚴格不等於 `cur_floor`）。
  - 若已達上限 150 人：HUD 提示 `"已達系統上限 150 人，無法新增"`，安全返回 `false`。
- **按下 `-`**：
  - 立即移除（殺死）系統中 1 個人（自 `active_ids[]` 隨機抽取 1 人，嚴格 $O(1)$ 選取）：
    - 若該人正處於 `STATE_DWELLING`：扣除該樓層停留計數 `dwell_count[cur_floor]--`。
    - 若該人正處於 `STATE_WAITING`：自該樓層候梯佇列 `wait_q[cur_floor]` 保序 Shift-Left 安全移除；若該樓層清空，任何 `assigned_floor == cur_floor` 的空車立即清除 `assigned_floor = -1` 並轉 `ELEV_IDLE`。
    - 若該人正處於 `STATE_IN_ELEVATOR`：自該台電梯 `passengers[]` 保序移除並 `elev->count--`；若車內變空且無有效 `assigned_floor`，立即安全歸零 `state = ELEV_IDLE`、`dir = 0`、`move_timer = 0`、`door_timer = 0`。
  - 若系統目前為 `0` 人：安全無動作並於 HUD 提示 `"大樓內目前無人"`。
- **按下 `R` / `r`**：
  - **所有電梯瞬間回到 `1F`**（不加計緊急歸位之 `usage`）：
    - 每台電梯**完整重置狀態**：`floor = 0`、`dir = 0`、`state = ELEV_IDLE`、`move_timer = 0`、`door_timer = 0`、`assigned_floor = -1`、`full_bypass_flash = 0`（徹底杜絕 `ELEV_DOOR_OPEN` 下 `uint8_t door_timer--` 下溢為 `255`、殘留警示閃爍或空車幽靈移動！）。
    - **車內乘客防呆**：以單趟保序壓實遍歷 `passengers[]`：
      - 凡目的地本為 `1F`（`dst_floor == 0`）者立刻於 `1F` 安全離場釋放，**同步累計 `exited_people++` 與 `exited_total_wait_ticks += person->total_wait_ticks`**（確保平均離場等待不壞帳）。
      - 目的地為 `2F ~ CF` 者留在車內並**同步更新 `person->cur_floor = 0`**；若整理後該電梯 `count > 0`，立即設 `dir = +1`、`state = ELEV_MOVING`（`move_timer = 0`），於下一回合起重新往上送客，全程維持 `active_count` 與所有不變量 100% 一致！
- **互動擴充功能（已納入正式規格）**：
  - **人流尖峰情境模式（`s` / `S` 循環切換）**：
    - `NORMAL`（預設，完全符合講義）：1F 每回合生 `0~2` 人，停留 `20~100`，離開時 80% 回 1F / 20% 跨樓層。
    - `MORNING`（上班尖峰）：1F 每回合生 `1~4` 人（仍嚴格夾限 `<= MAX_PEOPLE (150)`）。
    - `EVENING`（下班尖峰）：1F 每回合僅生 `0~1` 人；各樓層 `STATE_DWELLING` 倒數每回合加速扣 `3`（**飽和夾限於 `0`，嚴防 `uint16_t` 下溢**），且離開時 95% 回 1F / 5% 跨樓層。
  - **電梯故障維修模擬（`F1`~`F3` 或 `!`/`@`/`#` 對應切換第 1~3 台，避開 `1~3` 樓層加人鍵）**：
    - 維修狀態分為三段：`MAINT_NONE`（正常）→ `MAINT_DRAINING`（只下不上，安全送完現有乘客）→ `MAINT_OFFLINE`（停機離線）。
    - 進入維修時立即清除 `assigned_floor = -1` 且拒絕新派單與新上客；若當下本就空車（含 `ELEV_DOOR_OPEN` 且 `count == 0`），或**最後一位乘客下車／被 `-` 移除瞬間**，均**直接完成離場並立即轉為 `MAINT_OFFLINE` + `ELEV_IDLE`**（不進入最後一次 2 拍開門動畫，直接歸零 `dir = 0, move_timer = 0, door_timer = 0`，確保 `MAINT_OFFLINE ⇒ count == 0 && state == ELEV_IDLE` 不變量嚴格成立）。
    - 再次按下同鍵即恢復正常服務；若三台同時離線，中控安全跳過派單並於 HUD 顯示警示，絕不崩潰或死循環。
    - 若在 `MAINT_OFFLINE` 或 `MAINT_DRAINING` 期間按下 `R`：同樣瞬間歸回 `1F` 並安全處理去 `1F` 乘客；`MAINT_OFFLINE` 維持離線，`MAINT_DRAINING` 若清空則轉離線、若仍有去 `2F~CF` 乘客則送完後即離線。
  - **久候變色與擬真電梯視覺（全面純 ASCII／`ACS_*`，零 Emoji）**：
    - 候梯乘客依 `cur_wait_ticks` 動態變色：`< 20` 正常白、`20~39` 黃色、`>= 40` 亮紅粗體（一眼辨識塞車樓層）。
    - 電梯車廂擬真框線（統一固定 **9 欄寬度**防止對齊跑版）：上升 `| + 4 + |`、下降 `| - 4 - |`、開門 `| [ 4 ] |`（亮綠粗體）、待機 `|  |0|  |`、客滿不停靠亮紅 `A`（`FULL` 警示）、維修卸客 `| ! 3 ! |`（紫紅）、維修離線 `| X OFF |`（暗紅）。
    - 另提供獨立鍵：`Space` 暫停（**暫停期間仍允許執行 `1~C` / `-` / `R` / `s` / `F1~F3` / `!@#` 等互動熱鍵並立即重繪畫面，但不推進模擬時間**，每次互動皆須維持 `sim_check_invariants()`）、`n` 單步執行、`[` 減速、`]` 加速（避開 `-` 殺死人熱鍵）、`q` 安全離開。

---

## 3. 時間複雜度與空間複雜度設計

本系統採**固定靜態記憶體池（Zero `malloc`/`free`）**，所有指標皆使用固定陣列與穩定 `person_id`（`0..149`）。

### 3.1 核心資料結構
```c
#define NUM_FLOORS           12
#define NUM_ELEVATORS        3
#define ELEVATOR_CAP         10
#define MAX_PEOPLE           150
#define MOVE_TICKS_PER_FLOOR 2
#define HISTORY_LEN          60

typedef enum {
    STATE_FREE        = 0,
    STATE_WAITING     = 1,
    STATE_IN_ELEVATOR = 2,
    STATE_DWELLING    = 3
} PersonState;

typedef struct {
    uint8_t  state;
    int8_t   cur_floor;       // 0..11 (在電梯內時與電梯同步)
    int8_t   dst_floor;       // 0..11
    int8_t   elev_id;         // -1 或 0..2
    uint16_t dwell_remaining; // 20..100
    uint32_t cur_wait_ticks;  // 本次候梯等待時間
    uint32_t total_wait_ticks;// 個人累計等待時間
} Person;                     // 16 bytes (150 筆共 2,400 bytes)

typedef enum {
    ELEV_IDLE      = 0,
    ELEV_MOVING    = 1,
    ELEV_DOOR_OPEN = 2
} ElevState;

typedef enum {
    MAINT_NONE     = 0,
    MAINT_DRAINING = 1, // 維修排空中：只下不上，清完乘客即離線
    MAINT_OFFLINE  = 2  // 維修停機：不接單、不移動
} MaintState;

typedef enum {
    TRAFFIC_NORMAL       = 0,
    TRAFFIC_MORNING_RUSH = 1,
    TRAFFIC_EVENING_RUSH = 2
} TrafficMode;

typedef struct {
    int8_t   floor;                     // 0..11
    int8_t   dir;                       // -1, 0, +1
    uint8_t  state;                     // ElevState
    uint8_t  maint_state;               // MaintState
    uint8_t  move_timer;                // 0..1
    uint8_t  door_timer;                // 倒數至 0
    int8_t   assigned_floor;            // -1 或 0..11
    uint8_t  count;                     // 0..10
    uint8_t  full_bypass_flash;         // 客滿過站不載客視覺提示倒數 (0..2)
    int16_t  passengers[ELEVATOR_CAP];  // 穩定 person_id
    uint64_t usage;                     // 累積人樓使用量
    uint64_t carried_total;
} Elevator;                             // ~56 bytes (3 台共 168 bytes)
```
搭配：
- **穩定 ID 自由堆疊**：`int16_t free_stack[MAX_PEOPLE]` + `int free_top`（配置與釋放皆 $O(1)$）。
- **活躍乘客緊密集合**：`int16_t active_ids[MAX_PEOPLE]` + `int16_t pos_in_active[MAX_PEOPLE]` + `int active_count`（遍歷活躍人 $O(P)$、`-` 隨機抽殺 $O(1)$）。
- **每樓層候梯佇列**：`int16_t wait_q[NUM_FLOORS][MAX_PEOPLE]` + `int wait_count[NUM_FLOORS]`（$3.6$ KB），搭配 `uint8_t dwell_count[NUM_FLOORS]`（左側繪製直接 $O(1)$ 讀取數量；並加 `_Static_assert(MAX_PEOPLE <= 255, "dwell_count fits uint8_t")`）。
- **獨立 64-bit PRNG**：內嵌 `xorshift64*`（`splitmix64` 初始化＋零值保護常數），完全支援 `--seed` 跨平台重現。

### 3.2 複雜度分析表（令 $F=12$ 樓層、$E=3$ 電梯、$K=10$ 載客上限、$P \le 150$ 場上人數）

| 操作 | 時間複雜度 | 備註 |
| :--- | :---: | :--- |
| 新增／釋放 1 位乘客 | **$O(1)$** | `free_stack` ＋ `active_ids` Swap-Remove |
| 1F 每回合生人（0~2 人） | **$O(1)$** | 最多 2 次 $O(1)$ 配置與入隊 |
| 更新所有停留與等待計時 | **$O(P)$** | 僅遍歷 `active_ids[0..P-1]`（$P \le 150$） |
| 中控派車決策 | **$O(F \times E)$** | 常數級 $12 \times 3 = 36$ 次比較 |
| 單台電梯移動／上下客 | **$O(K + W_f)$** | $K \le 10$、單樓候客 $W_f \le P \le 150$ |
| 按 `-` 隨機移除 1 人 | **$O(K + W_f)$**（抽樣 $O(1)$） | 依狀態安全從電梯或樓層佇列拔除 |
| 按 `R` 全電梯瞬間回 1F | **$O(E \times K)$** | 至多處理 30 名車內乘客 |
| 單回合總時間複雜度 | **$O(P + F \cdot E + E \cdot K)$** | 因 $P \le 150$，單回合極快（微秒級） |
| **總空間複雜度** | **$O(P_{\max} \cdot F)$（固定約 8 KB）** | 全靜態陣列，零 `malloc`/`free`、零洩漏 |

---

## 4. 邊界限制與防呆清單（Edge Cases & Foolproofing）

| 情境 | 防呆處理方式 |
| :--- | :--- |
| 系統人數達到 150 上限 | 1F 生人夾限 `min(rand_0_2, 150 - active_count)`；按 `1~C` 超過上限時拒絕新增並於 HUD 提示，嚴防陣列越界。 |
| 系統為 0 人時按 `-` 或計算平均等待 | `-` 安全無動作並提示；平均等待時間檢查分母 `== 0` 直接顯示 `0.00`，絕不出現 `NaN` / `inf` / 除以 0。 |
| 電梯客滿（10 人）路過有人叫梯的樓層 | 僅在車內有人於該層下車時才停靠；否則直接通過不停留載客。 |
| 開門停靠時間浮點進位精度誤差 | 採純整數 `(io_count * 7 + 9) / 10` 再與 `2` 取最大值，絕不因 `ceil(10 * 0.7)` 浮點誤差變成 `8`。 |
| 按 `R` 全電梯瞬間回 1F 時車內仍有乘客 | 車內目標為 1F 的乘客立刻安全下車消失；非 1F 乘客保留於車內並清空 `move_timer`/`door_timer` 重新排程，不遺失人頭、不壞帳。 |
| 兩台電梯同時在 1F 搶載同一批人 | 中控鎖定一次只喚醒 1 台最低使用量電梯開門，唯有該台裝滿仍有剩餘排隊者時才開啟下一台最低使用量電梯。 |
| 乘客離開樓層選到自己目前所在樓層 | 20% 跨樓層轉移強制排除 `cur_floor`（確保 `dst_floor != cur_floor`），絕不出現「在 5F 搭電梯去 5F」。 |
| 單樓層排隊或停留人數過多超出畫面欄位寬度 | 每層高度固定 1 列（確保 12 層＋標題／HUD／操作列可完整塞入 28 列）；3 座電梯井道各採固定 9 欄（共 27 欄）＋樓層標籤與邊框（約 11 欄），剩餘水平寬度**依 `COLS` 動態分配**給左側停留區與中間排隊區（在最小 `80×28` 視窗下採緊密無空白排列並預留尾端 `+N` 4 欄空間，寬視窗再自動展開），絕不蓋到右側電梯井道！ |
| 累積使用量超過 4 位數（如 `> 9999`） | 車廂寬度統一固定 9 欄（如 `|__101__|`），破萬時自動精簡底線顯示（如 `|_12345_|` 或 `|_12.3k_|`），絕不撐爆井道排版。 |
| 熱鍵 `-`（殺死人）與減速鍵撞車 | 調速鍵獨立指定為 `[`（減速）與 `]`（加速），與 `-` 完全分離。 |
| CLI 參數非法輸入（`--seed` / `--max-total`） | 以 `strtoull` / `strtol` 嚴格檢查尾字元、負數、溢位與 `--max-total == 0`，非法參數立即印出明確使用說明並回傳非零退出碼。 |
| Windows PDCurses 視窗縮放／異常退出／字元集 | 必呼叫 `keypad(stdscr, TRUE)` 與 `cbreak()`（同時於 `getch()` 處理 `ch == 3` 的 `Ctrl+C` 雙保險）；`KEY_RESIZE` 呼叫 `resize_term(0, 0)` 後必執行 `erase()` 清殘影；小於最小視窗 `80×28` 顯示放大提示；停用 `A_BLINK`；主迴圈採 20ms 短切片並以 `while ((ch = getch()) != ERR)` 排空輸入佇列（遇 `q`/`Ctrl+C` 立即 `break`，排空後統一重繪一次防閃爍）；`ui_active` 保護 `endwin()`；`SetConsoleCtrlHandler` **僅設定 `volatile sig_atomic_t` 停止旗標**（絕不在 handler 執行緒直接呼叫非執行緒安全之 `endwin()`）；嚴格標頭檔隔離（`<curses.h>` 僅在 `ui.c` 引入、`<windows.h>` 僅在 `main.c` 引入，防巨集衝突）；終端機繪製全面限定標準 ASCII / `ACS_*`（禁止輸出 Emoji）。 |
| 單台或多台電梯進入維修（含全數 3 台離線） | `MAINT_DRAINING` 嚴格「只下不上」並清除 `assigned_floor = -1`；最後乘客下車或被 `-` 移除（或空車狀態含空門開門時按維修）均**瞬間轉 `MAINT_OFFLINE` + `ELEV_IDLE`（不開門 2 拍、歸零計時器）**；全數離線時中控安全無派車並在 HUD 顯示離線警告。 |
| 下班尖峰加速扣減停留時間 | 採飽和減法 `dwell_remaining = (dwell_remaining > 3) ? dwell_remaining - 3 : 0`，嚴防 `uint16_t` 無號數下溢成 `65535`。 |
| 內部狀態一致性防禦（Debug Invariant） | 實作 `sim_check_invariants(const Sim *sim)`：驗證 `active_count + free_top == 150`、`pos_in_active` 與 `active_ids` 雙向一致且無重複 ID、三種狀態人數總和 `== active_count`、每層 `wait_count[f]` 與 `dwell_count[f]` 與 `people[]` 完全吻合、每台電梯 `0 <= floor < NUM_FLOORS` 且 `count <= 10` 且乘客皆指向該電梯並滿足 `person.cur_floor == elev->floor`、`ELEV_IDLE` 必滿足 `dir == 0 && door_timer == 0 && move_timer == 0 && assigned_floor == -1`、`ELEV_MOVING` 必滿足 `(dir == -1 || dir == +1) && 0 <= floor + dir < NUM_FLOORS`（且空車時必有 `assigned_floor != -1 && maint_state == MAINT_NONE`）、`ELEV_DOOR_OPEN`（回合結束點）必滿足 `door_timer > 0`、`assigned_floor != -1` 必滿足 `0 <= assigned_floor < NUM_FLOORS && wait_count[assigned_floor] > 0 && count < ELEVATOR_CAP && maint_state == MAINT_NONE`、`MAINT_OFFLINE` 必滿足 `count == 0 && state == ELEV_IDLE`、`MAINT_DRAINING` 必滿足 `count > 0 && assigned_floor == -1`、所有等待乘客滿足 `dst_floor != cur_floor`。 |

---

## 5. 建置策略與單元測試清單（`tests/test_elevator.c`）

### 5.1 建置策略
- 沿用與 Project A 相同的 Windows MinGW-w64 + 內嵌 `third_party/pdcurses` 離線靜態建置架構；`<stdbool.h>` 必先於 `<curses.h>` 引入；嚴格編譯警告 `-std=c11 -Wall -Wextra -Wpedantic -Wshadow -Werror` 僅套用於 `src/` 與 `tests/`，且 CMake 對 PDCurses 標頭檔路徑必須加上 `SYSTEM`（`target_include_directories(... SYSTEM PRIVATE third_party/pdcurses)`）避免 `-Wpedantic -Werror` 誤報第三方標頭警告。
- **GCC 15.2（預設 C23）關鍵相容設定**：CMake 必須明確為 `third_party/pdcurses` 靜態庫 target 指定 `-std=gnu99`（因 GCC 15 預設 C23 將 `bool` 視為語言保留字，未指定 C99 會導致 PDCurses 定義 `bool` 編譯失敗）。

### 5.2 自動化單元測試清單（`tests/test_elevator.c`，使用 `<assert.h>`）
1. **純整數停靠時間公式與精確時序測試**：
   - 驗證 `io_count = 1..20` 全部與 `max(2, ceil(io * 0.7))` 精確一致（重點驗證 `1, 2, 3, 5, 10, 20`）。
   - **精確時間軸測試（涵蓋情況 A 與情況 B）**：驗證「移動 1 層（2 ticks）＋停靠 `dwell = 2`（2 ticks）＋再移動 1 層（2 ticks）」總耗時嚴格為 `6` ticks；以及 `ELEV_IDLE` 原地被喚醒開門 `dwell = 2` 精確停留 2 ticks（第 1 拍結束 `door_timer == 1`、第 2 拍關門、第 3~4 拍移至下一層），絕無 Off-by-one。
2. **移動速度與使用量公式測試**：
   - 空車（0 人）從 1F 移至 5F：必耗時 `4 × 2 = 8` 單位時間，且使用量精確增加 `(0 + 3) × 4 = 12`。
   - 載 4 人移 3 層：耗時 `6` 單位時間，使用量精確增加 `(4 + 3) × 3 = 21`。
3. **客滿不停留載客與多乘客下車壓實測試**：
   - 塞滿 10 名目的地皆為 `CF` 的乘客，於 `5F` 放置候客，驗證電梯經過 `5F` 時**不停靠、不延遲**直接通過；若其中 3 人目的地為 `5F`，驗證 3 人皆完整下車（無漏卸客）並立即上 3 人（`io_count = 6`，停留 `5` 單位時間）。
4. **中控派車雙規則與 LOOK 方向／FIFO 測試**：
   - **非 1F 叫梯與平手打破**：3 台電梯位於 `1F / 6F / CF`，`7F` 有人叫梯 → 派最近的 `6F`；驗證等距時選 `usage` 較小者；驗證 3 台全忙釋放後不漏派。
   - **1F 叫梯與超量排隊**：3 台電梯皆在 `1F` 且使用量分別為 `50 / 20 / 80` → 派 `20` 開門；當 1F 排隊超過 10 人（如 15 人）時，驗證多台待機電梯依使用量由小到大依序接手。
   - **方向區分、防假涵蓋與派單衝突測試**：`6F` 同時有上行與下行候客，驗證上行電梯僅順載上行乘客並嚴格維持剩餘下行乘客之 FIFO 順序、不逆載；驗證空車赴派單 `10F`（下行）途中不因順載 `5F→CF` 造成 `10F` 逆載或空開門；驗證 `MAINT_DRAINING` 與短程車不造成高樓層假涵蓋；驗證他梯同回合接光 `assigned_floor` 候客後，原本赴單的空梯立即釋放不浪費拍數。
5. **乘客 150 人上限與生命週期測試**：
   - 塞滿 150 人後再推進多回合，驗證 1F 停止生人且 `active_count` 絕不超過 `150`；呼叫手動新增 `1~C` 回傳 `false`。
   - 驗證停留時間嚴格落於 `[20, 100]`、`2F~BF` 與 `CF` 觸發 20% 跨樓層轉移皆嚴格落於 `2F~BF` 且 `dst_floor != cur_floor`、到達 1F 後確實消失釋放名額。
6. **互動加分熱鍵核心邏輯測試（`1~C`、`-`、`R`）**：
   - `1~C` 新增於任意樓層皆立即可被派車接走。
   - `-` 分別測試移除「停留中」、「排隊中（含殺光 `assigned_floor` 唯一候客後空車即時釋放）」、「電梯內（含殺光開門中最後乘客歸零 `door_timer`）」與「0 人空大樓」邊界，每次皆通過 `sim_check_invariants()`。
   - `R` 分別於電梯「`ELEV_MOVING` 行駛中」與「`ELEV_DOOR_OPEN` 開門中」且載有多名乘客（含去 `1F` 與 `8F`）時觸發：驗證 3 台全瞬間歸 `1F`、`door_timer == 0` 不下溢、`full_bypass_flash == 0`、去 `1F` 乘客正確離場且同步累計 `exited_total_wait_ticks`、去 `8F` 乘客 `cur_floor == 0` 未遺失且後續順利送達 `8F`。
7. **統計正確性與防除零測試**：
   - 驗證空場平均等待為 `0.0`；單一可控場景手算等待回合數（當回合上車為 0、多等 1 回合為 1）與統計輸出完全吻合。
8. **尖峰情境與維修模式測試**：
   - `MORNING` 尖峰測試：於 `active_count = 148` 時驗證單回合生人嚴格夾限不超過 `150`；`EVENING` 尖峰測試：驗證 `dwell_remaining = 1, 2` 加速扣減歸 `0` 不發生 `uint16_t` 下溢。
   - **電梯維修完整測試**：載客中按維修進入 `MAINT_DRAINING` → 經過候客樓層不載客、送完現有乘客即自動進入 `MAINT_OFFLINE`；測試 `-` 殺死 `MAINT_DRAINING` 最後乘客立即轉 `MAINT_OFFLINE`；測試全 3 台同時離線推進 50 回合不崩潰且復原 1 台後立即恢復派車；測試 `R` 於維修中觸發維持不變量。
9. **長跑壓力與防餓死測試**：
   - 多組 `--seed`（含 `seed = 0`）連續模擬 5,000 回合（穿插尖峰切換與維修開關），每回合驗證 `sim_check_invariants()`，並驗證最終所有歷史叫梯皆獲得服務（無永久卡死電梯）且同 `--seed` 兩次執行結果 100% 相同。

---

## 6. 後續可選擴充（保留未納入本階段）
- 負載均衡長條圖＋平均等待趨勢小圖（可視開發進度與終端機高度決定是否追加）。

---

## 7. 開發里程碑（實作順序）
1. **M1 — 建置環境與 PDCurses 整合**：建立 `final-project-b/` 與 CMake 靜態建置（PDCurses 獨立指定 `-std=gnu99`）。
2. **M2 — 核心引擎與中控（`sim.c`）**：完成乘客池、電梯狀態機、LOOK＋中控派車、尖峰模式、維修狀態機、統計與 `sim_check_invariants()`。
3. **M3 — 單元測試全通過（`tests/test_elevator.c`）**：跑通上述 9 大類自動化測試。
4. **M4 — 12 層樓視覺化介面（`ui.c` + `main.c`）**：還原 Slide 12 大樓＋3 座井道畫面、久候變色、擬真電梯框線、HUD 統計與完整熱鍵控制（`1~C` / `-` / `R` / `s` / `F1~F3` / `!@#`）。
5. **M5 — 整合驗收與報告更新**：確認可流暢錄製 Demo，並將設計與除錯紀錄補回總報告。
