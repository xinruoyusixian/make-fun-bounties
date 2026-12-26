# solver-toolkit — 平衡 k 路图划分优化题求解模板

适用题型：把 N 个元素分到 K 组、每组 ≤ CAP，**同组边权重和最小**（等价于
max-k-cut）。LogicPot `family=ring`（ringers/rounds/per_round/quarrels）就是
这一型；make.fun 等平台出现「分组 + 同组冲突权重最小 / 跨组收益最大」也是
这一型。先用 `tools.py stats` 看结构再决定参数。

## 文件

| 文件 | 用途 |
|---|---|
| `solver.cpp` | 主求解器（C++17，零依赖，多线程 portfolio） |
| `tools.py` | `convert` instance.json→edges.txt；`verify` 独立验分；`stats` 结构分析 |
| `build.sh` | 编译 |
| `benchmark-finale.md` | 2026-12-25 finale instance 上的离线 benchmark 记录 |
| `results/` | benchmark 输出（best 解 + 日志） |

## 快速开始

```bash
./build.sh
python3 tools.py stats instance.json                 # 看密度/权重/约束松紧
python3 tools.py convert instance.json edges.txt     # 打印 --n/--k/--cap
# 从零跑 10 分钟
./solver --edges edges.txt --n 700 --k 10 --cap 72 --seconds 600 \
         --threads 4 --rng 42 --out run1_
# 有种子解（上次最好/榜单解）续跑
./solver --edges edges.txt --n 700 --k 10 --cap 72 --seconds 600 \
         --threads 4 --rng 43 --seed-file run1_best.txt --out run2_
# 提交前独立验证（必做）
python3 tools.py verify run2_best.txt --instance instance.json --expect <日志FINAL分>
```

输出：`<out>best.txt`（每节点组号，空格分隔）、`<out>best_score.txt`；
stdout 最后一行是最好分，stderr 有 `[t秒] NEW BEST 分` 时间线。
**提交前必须用 verify 独立复算**（防 score 跟踪漂移/格式错误），并确认
长度=N、组号∈[0,K)、每组≤CAP。提交动作本身不在本模板内，按当期规则另行确认
（免费次数、截止、资格先核提交页再制作——2026-12-25 教训）。

## 算法（portfolio，4 线程分工）

核心状态：`cnt[u][t]` = u 到 t 组的边权重和，move/swap 的 delta 全部 O(1)，
更新 O(度)。在此之上：

1. **最陡禁忌游走**（构造/polish 主力）：每轮全扫描 N×K 取最好 move
   （可上坡），禁忌 tenure 30–90 + aspiration + 后期频率惩罚；与精确
   1-move/1-swap 下降交替。纯下降会卡在差的 1-swap 局部最优
   （finale：贪心+下降 ≈1280，禁忌游走 ≈950）。
2. **引导式模拟退火**（深搜）：冲突节点偏置选点、最便宜/次便宜目标组、
   成员表内 best-of-6 swap 伙伴、整数 delta 的 exp 表、周期内捕获中间最优、
   polish 终态探索新盆地。温度 T0≈1.6–2.6 → 0.04，周期 5–9 秒重加热。
3. **限制子问题 SA（LNS）**：随机抽 2 组/3 组整体重分，或冲突偏置子集
   （130–220 节点）任意目标组重排；子集外节点固定，`cnt` 已含外部场，
   delta 是精确全局 delta。1-swap 局部最优靠这种协调重排突破。
4. **Destroy-repair LNS**：删 25–260 个冲突节点贪心重插（带噪声）。
5. **路径重连**：共享多样种群池（overlap>0.92 去重），父代 A→B 标签对齐后
   逐步最便宜变换，取中间最优再 polish。注意 GPX 交叉对这类「反社区」划分
   无效（finale 实测 812×816 子代原始分 ≈1485），不要用。
6. **随机贪心重启**喂种群多样性。

线程分工：t0 偏 LNS-SA+SA，t1 均衡，t2 偏路径重连，t3 偏新鲜重启。
机器核数自己查（`nproc`）；本机 nproc=4 但 CPU 配额 1.5 核，4 线程仍可
（portfolio 多样性），纯吞吐场景可试 `--threads 2`。

## 题型识别与参数调优

先跑 `tools.py stats`，看四件事：

- **密度/度**：finale 密度 9.7%、平均度 68、权重均匀 1–5、无植入结构
  （特征值谱是随机图半圆律、谱聚类无效）。随机均衡划分期望分 ≈7074，
  最优 ≈720–780——优化空间来自反相关分配，属 Potts 自旋玻璃型硬优化，
  预期改进随时间对数式变慢，长跑+多种子比单跑调参重要。
- **容量松紧** `slack=K*CAP-N`：finale slack=20（很紧），多数步是 swap；
  move 让组大小漂移（最优解组大小 66–72 不等），不要强制等分。
  slack 大时 move 占比自动上升，无需改参。
- **权重尺度**：SA 温度按权重单位标定（delta 典型 1–10 时 T0≈2）。
  权重放大 c 倍 → T0 同倍放大（改 `worker()` 里 T0/T1 与 saRestricted 的
  1.3/0.03）；权重为浮点时先乘倍数取整（solver 按整数权重设计）。
- **规模**：N≤3000 时建 N×N 权重矩阵加速 swap delta；更大 N 时矩阵自动
  关闭（swap delta 中 W(u,v) 按 0 计——**大 N 前先改这里**，或先抽稀）。
  K≤64（路径重连/池对齐的定长数组）。

调优顺序（每次只改一处，固定 `--rng` 与时长对比）：
① 总时长/种子文件（收益最大）；② SA 周期长度与 T0（`worker()` mode 4）；
③ LNS 子集大小与切片时长（mode 5）；④ polish patience（太贵会吃预算，
finale 上 cycle polish patience 2000–2200、轮数 ≤4 是平衡点）。

## 已知短板 / 下一步候选

- 从强种子（812）出发突破很慢：1-swap 局部最优、独立最优间 overlap 仅
  ≈0.20，盆地互不相关。候选升级：并行回火（replica exchange）、
  精确子问题（CP-SAT/MIP 只解 60–100 节点子集，全局模型 600 秒无改进
  已验证无效）、多层粗化（补图重边匹配，KaHIP 补图路线实测 858 不佳）。
- 均值场/确定性退火圆整 ≈1000、谱方法 ≈3000，均不如贪心+禁忌，仅作
  多样性种子候选。

## finale 参考数字

见 `benchmark-finale.md`。要点：旧 solver9 长退火 900 秒/轮多轮到 812；
本模板从零与种子两种跑法的时间-分数曲线在该文件里，提交/续跑决策以它为准。
