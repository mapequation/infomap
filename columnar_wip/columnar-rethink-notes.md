# Columnar search rethink — experiment log

Working notes + scratchpad for making the columnar hierarchical search faster/more
flexible. Tracked WIP doc under `columnar_wip/` on branch `columnar-hierarchical-core`,
baseline commit `d5b17d12`. Experiments run in isolated worktrees under `scratchpad/`;
the shipped core changes are committed on the branch.

Convention: **always report codelength (bits) AND time**. Time that matters = the
`Done trial` optimize timer (build+optimize+materialize) and end-to-end `real`.
Primary signal network: `web-NotreDame.net -d` (325k nodes, directed — where time hurts).
Generality checks: `science2001.net -d`, `netscicoauthor2010.net` (undir), `politicalblogs.net`.

Single-thread (`MODE=release OPENMP=0`), `--seed 123 -N1`.

---

## TL;DR (what to do)

**The one shipped win: raise the refine knee 1e-3 → 5e-3** (committed `36efd697`). webND -d ~18% faster
search for +0.06% codelength (seed-stable); every other benchmarked net bit-identical (they run one
sweep). Simple, robust, and it turned out to make the fancier ideas redundant.

Everything else was tested and NOT shipped, with evidence:
- **gpcache** (grandparent-incremental k=0 cache): bit-exact and −15% *at knee 1e-3*, but a SUBSTITUTE
  for the knee — at the shipped 5e-3 it's neutral on webND and −20% *slower* on shallow/memory nets
  (overhead with too few re-runs to repay). Dropped (F13). Would only pay off at a tight knee / full
  convergence.
- **organic build + bubble (A/B)**: valid schedule (matches converge single-trial with a from-singletons
  tune, F10), but on the fair best-of-N metric it's 1.7–2.5× slower and no better (F11); limiting the
  bubble depth (leaf-once etc.) helps but stays dominated (F12).
- **flex / `-F`**: webND-specific fast dial — catastrophic on memory (air30k +14/15%), neutral/slower on
  shallow nets. Keep as a dial, not a default.
- Ruled out earlier: seeded re-tune / C1 (basin-trapped, F7); B1 incremental gate (negligible when
  gated); D1 queue-moving (moveLoop already has a dirty-set).

**Overarching lesson (Daniel's methodology): compare fairly — best-of-N + total time — against the
CURRENT default.** Several ideas looked good single-trial or at a stale knee and lost when measured
properly. Follow-up worth a look: **on memory nets the interior refine can HURT** (coarsening
interaction, F3). See findings F1–F13 below.

---

## Baselines (commit d5b17d12, this machine)

| network | engine | codelength | lvl | trial s | e2e s |
|---|---|--:|--:|--:|--:|
| web-NotreDame -d | OO | 5.566937317 | 8..12 | — | ~15.9 |
| web-NotreDame -d | columnar converge (`-C`) | 5.569547986 | 6 | ~2.6 | ~3.9 |
| web-NotreDame -d | columnar fast (`-C -F`) | 5.626580431 | 5 | ~1.8 | ~3.1 |

(other networks filled in below as measured)

### Anatomy of the default converge search (measured earlier, native path)
- read+flow(power-iter)+write ≈ 1.3s (shared infra)
- native SoA build (`buildColumnarLeafInput`) 0.015s
- ingest 0.014s
- bottom two-level 0.57s
- screen (2× up-build) 0.21s
- **refineHierarchy (interior refinement) ≈ 1.45s = DOMINANT** (coarsen ≈0 for base)
- materialize 0.31–0.47s

Per gated refine step: full `m_hierLevels`+`m_hierAssign` COPY (save), per-grandparent
sub-network CSR rebuilt from scratch, re-cluster from SINGLETONS, full O(n_leaves)
`hierarchicalCodelengthFromStack` recompute, copy-back on revert.

Known duplication: `refineBottomWithinParents` (flex) ≈ `refineLayerWithinGrandparent(0)`
(converge) — same op, differ only in acceptance policy.

---

## Experiment plan
- **A** understand: (A1) split refineHierarchy time; (A2) ablate converge's +1% quality
  (screen count / k>0 layers / gating).
- **B** bit-exact efficiency: (B1) incremental gate — save/recompute only touched levels;
  (B2) cache sub-network topology across passes.
- **C** cheaper refinement: (C1) seed grandparent re-cluster from current partition + fine-tune
  (vs singletons); (C2) best-of-both — flex bottom + interior refine of higher layers only.
- **D** primitive rethink: (D1) queue-based local moving (Leiden-style); (D2) interleave up-build+refine.
- **E** unify into one configurable refine (flex/converge as presets).
- **N** (user idea) grow organically: refine after each new level, bubble up/down, not always to
  the bottom, adapt to max benefit.

Lab strategy: ONE instrumented "lab" build with env-gated knobs (timers, screen count, max
refined layer, gate on/off, seed policy, incremental gate) so the A/B/C matrix runs without
per-variant rebuilds.

---

## Findings log
(newest insights appended here)

### F1 — Baselines across networks + KEY DIRECTIONAL INSIGHT (commit d5b17d12)

| network | OO cl | converge cl (trial s) | fast cl (trial s) | fast vs converge |
|---|--:|--:|--:|--|
| web-NotreDame -d | 5.566937 | 5.569548 (2.6) | 5.626580 (1.8) | +1.0% cl, **~30% faster** |
| science2001 -d | — | 7.833437 (0.38) | 7.833437 (0.55) | identical cl, **slower** |
| netscicoauthor2010 | — | 4.064763 (.003) | 4.074342 (.002) | +0.23% cl |
| politicalblogs -d | — | 6.758422 (.008) | 6.758422 (.012) | identical cl, slower |
| air30k (states) | 5.394367 (1.6) | 5.480216 (0.58) | **6.306279** (0.54) | **+15.1% cl**, no time win |

**INSIGHT (redirects the whole effort):** the fast/flex path is *only* a win on
web-NotreDame. Everywhere else it is neutral-to-catastrophic — on the air30k state
network it is **+15%** codelength for zero time saving, and on shallow nets (sci2001,
polblogs) it is actually *slower* (flex still does ~2 full bottom re-clusters + per-
grandparent sub-networks, while converge's screened+incremental refine is cheap when the
hierarchy is shallow). So the interior-layer refinement that flex skips is **essential**,
not optional. => The rethink should **preserve converge's quality and cut its cost**
(directions B: bit-exact efficiency, C1: cheaper same-quality refine), NOT generalize flex.
`-F` remains a valid webND-specific fast dial, but is not the template for the new default.

### F2 — A-phase profile + ablation (webND -d, lab build, LAB_* env knobs)

| variant | codelength | lvl | refine s | K0 / Khi | gate calls/acc |
|---|--:|--:|--:|--:|--:|
| default (screen2, allK, gated) | 5.569548 | 6 | 1.504 | 1.222 / 0.273 | 16 / 10 |
| screen1 (1 up-build) | 5.591320 | 5 | 1.653 | — | 13 / 8 |
| maxK=0 (bottom refine only) | 5.634143 | 6 | 0.415 | 0.411 / 0 | 3 / 1 |
| maxK=-1 (NO interior refine) | 5.726246 | 6 | 0.004 | 0 / 0 | 2 / 0 |
| ungated (accept all) | 5.569609 | 6 | **5.719** | 1.193 / 0.260 | **2012 / 1012** |
| screen1 + maxK=0 | 5.626580 | 5 | 0.451 | — | 3 / 1 |

**Quality decomposition (webND -d):** build-only floor **5.7262** → +bottom(k=0) **5.6341** →
+higher-layers(k>0) **5.5695**. So:
- **The higher-layer refinement (k>0) is the single best deal: 5.6341→5.5695 (−1.1%) for only ~0.27s.**
  Flex throws exactly this away → that's why flex is bad on air30k/general.
- Bottom refine (k=0): 5.726→5.634 (−1.6%) but costs the most (K0=1.22s) because the dirty-set
  **re-runs k=0 ~3×** across sweeps (each k=0 pass ~0.41s; k=1 acceptance re-dirties k=0).
- Screening the 2nd up-build strategy: 5.5913→5.5695 (−0.39%), cheap (~0.15s). Worth keeping.

**Gating (webND -d):** gated vs ungated give ~identical codelength (5.569548 vs 5.569609) but
gated is **3.8× faster** (16 vs 2012 refine calls). The gate's value is *convergence/early-stop*,
NOT quality. copy+recompute are negligible when gated (0.05s over 16 calls) → **B1 (incremental
gate) is NOT worth it for the default** (only mattered in the degenerate ungated case). Scratch B1.

**flex == screen1 + maxK=0, bit-exact (5.626580, 5 lvl).** Confirms flex is just a preset of the
general refine → validates unification (E).

**=> Revised priorities.** The dominant cost is the **k=0 bottom re-partition re-run ~3× from
singletons** (1.22s). Attack it with **C1: seed each grandparent re-cluster from the CURRENT
partition + fine-tune** instead of from singletons (the partition barely changes between sweeps once
good). Keep k>0 (cheap, high-value) and screening. Also test **sweep cap `-T`** (does k=0 really need
3 passes?).

### F3 — sweep-cap dial (webND -d) + air30k interior-refine anomaly

**Sweep cap `-T` (webND -d):** T1 `5.593203` (refine 0.49s) → T2 `5.572794` (0.95s) → T0/converge
`5.569548` (1.45s). Extra sweeps pay with clear diminishing returns; T2 is within 0.06% at ~34%
less refine time, T1 within 0.42% at ~66% less. A legitimate speed/quality dial already exposed via
`-T`. (Each sweep ≈ one more k=0 re-run — confirms the re-run cost.)

**air30k (memory/state) — interior refinement HURTS.** internal==materialized both ways (no metric
bug). build+coarsening only (`LAB_MAXK=-1`, interior skipped) = **5.477628** (0.50s) is BETTER and
faster than default (interior+coarsening) = **5.480216** (0.58s). Mechanism: `maxK` caps only the
interior loop; the **coarsening loop still runs** (active for memory, no-op for base). The gated
interior refine makes locally-improving moves that push the partition into a basin where the
subsequent coarsening lands *worse*. Greedy-local, worse-global-after-next-stage. Also explains why
flex's *ungated* `refineBottomWithinParents` is catastrophic on air30k (6.306): ungated accepts
base-proxy gains that wreck the memory objective. **Lead (verify on more state nets/seeds): for
memory, skip interior refine or run coarsening last/again — potential free quality+speed win.** Not
the base-search focus; recorded for follow-up.

### F4 — C1 (seed re-runs from current) + D1 already done + the principled fix

**D1 (queue-based local moving) is ALREADY implemented:** `moveLoop` uses a per-unit dirty-set
(`if (!dirty[u]) continue;`) and only re-examines dirty units. The move primitive is already
incremental → D1 deprioritized.

**C1 (seed k=0 re-runs from current partition + fine-tune) — modest trade, NOT free (webND -d):**
refine 1.438→0.948s (−34%) but codelength 5.569548→**5.584307 (+0.27%)**. Seeded fine-tune only does
local moves, so on a grandparent whose membership changed (from the k=1 refine) it can't *repartition*
the way from-singletons can → weaker per-step gains → worse fixpoint (still gated, each step improves,
just less). Only affects DEEP nets (shallow nets run 1 sweep, no re-runs, C1 no-op). Verdict: a
webND-specific speed/quality dial, inferior to ↓.

**THE PRINCIPLED FIX (next): grandparent-level incremental refinement (bit-exact).** Why does k=0
re-run ~3× cost 1.2s? Because each re-run re-clusters *every* grandparent from singletons, but a k+1
refine only changes the membership of a *few* grandparents. Track which grandparents changed and
re-cluster ONLY those (keep from-singletons quality). Same result as full re-runs (bit-exact), skips
the unchanged majority. Expected: most of C1's speed with NONE of its quality loss. This is the real
target.

### F5 — knee/sweep dial (the practical ship-now win) + seed stability

converge does exactly **3** interior sweeps on webND -d (T3==converge). The 3rd sweep costs ~18-20%
of the trial for only +0.06% codelength. Raising the diminishing-returns knee to **5e-3** (via
`--tune-iteration-relative-threshold 5e-3`, or as the columnar default) drops it:

| net | converge | knee 5e-3 | effect |
|---|--:|--:|--|
| webND -d (seed 123) | 5.569548 / 2.54s | 5.572794 / 2.08s | +0.06% cl, **−18% trial** |
| webND -d (seed 1) | 5.568038 / 2.57s | 5.573451 / 2.06s | +0.10% / −20% |
| webND -d (seed 42) | 5.573738 / 2.52s | 5.576462 / 2.07s | +0.05% / −18% |
| science2001 -d | 7.833437 | 7.833437 | **identical** |
| netscicoauthor2010 | 4.064763 | 4.064763 | **identical** |
| politicalblogs -d | 6.758422 | 6.758422 | **identical** |
| air30k (states) | 5.480216 | 5.480216 | **identical** |

Seed-stable ~+0.06% / −18% on webND; **bit-identical on every other net** (they do 1 sweep, knee
never triggers). With `-N` the per-trial saving buys more trials → likely net-positive quality.

---

### F6 — rec #2 IMPLEMENTED + VERIFIED BIT-EXACT (grandparent-incremental k=0 cache)

Implemented in the lab worktree (`LAB_GPCACHE=1`): content-keyed cache for the k=0 refine, keyed on
(grandparent leaf-set S, exit). On a cache hit skip the sub-network build + two-level and reuse the
stored sub-partition. Bit-exact because level-0 leaves are immutable and S is emitted in stable
(ascending-id) order.

**Bit-exact verified** — base == gpcache, every seed and net:
- webND -d: seed 1 `5.568037711`, seed 42 `5.573738129`, seed 7 `5.575470062`, seed 123 `5.569547986` — all EXACT.
- sci2001 -d `7.833436601`, netsci `4.064762711`, air30k `5.480216499` — all EXACT.

**Speed (webND -d, seed 123):** refine 1.41→1.10s (K0 1.15→0.83s, **−28%**), trial 2.49→2.22s (**−11%**),
zero quality change. Cache hit-rate ~54% on re-runs (refine(1) churns ~46% of grandparents each sweep,
which caps the win). Inert on shallow nets (single sweep → all misses, still bit-exact).

**gpcache + knee5e-3 (webND -d):** trial 2.49→**1.94s (−22%)**, cl 5.572794 (+0.06%). Complementary:
knee drops the low-value 3rd sweep, gpcache accelerates the surviving re-runs.

Caveat found: `lab.sh` hardcoded `--seed 123` (overrode passed seeds) — fixed by running the binary
directly for the seed sweep. No code bug.

---

### F7 — OO-style fine+coarse seeded re-tune (Daniel's idea) + the stale-seed insight

Implemented the OO fine/coarse tune from the current partition (seed pass-1 of optimizeTwoLevel =
fine-tune, then aggregation = coarse-tune; `LAB_SEED=2`). Also confirmed the move loop ALREADY lets a
node split into a new module, so C1's weakness was the missing coarse (whole-submodule) moves.

webND -d re-run strategy (all knee 1e-3, ~3 sweeps): SEED0 from-singletons **5.569548** / refine 1.45s;
SEED1 fine-only (C1) **5.584307** (+0.27%) / 0.93s; **SEED2 fine+coarse 5.576778 (+0.13%) / 0.97s.**
Coarse-tune halves C1's loss — Daniel's intuition confirmed — but still doesn't match from-singletons.

**Why (key insight):** the grandparents that a k+1 refine dirties are the ones whose leaf-set CHANGED
(~46% each sweep). For those, the "current sub-partition" seed is STALE (it's the partition of a
different composition) → seeding converges to a nearby-but-worse optimum. Seeding is only accurate
where the grandparent is UNCHANGED — and those are exactly the ones gpcache already reuses bit-exactly.
So on the current build-then-refine schedule, **gpcache (reuse unchanged bit-exact + rediscover changed
from-singletons) is strictly better than seeding the changed ones.** Seeding pays off only if
grandparents are tuned while their composition is fresh — which is precisely what Daniel's
"grow-organically" idea (build one level, tune, bubble) would arrange. => the two ideas are linked:
**organic build makes seeded re-tune viable; on the current schedule, use gpcache.**

### F8 — Option A (organic up-build, tune each layer once while fresh)

`optimizeOrganic` (`LAB_ORGANIC=1`): interleave a seeded fine+coarse gated tune of layer (top-2) each
time a new top level forms. Grandparent invariant makes mid-build tuning safe.

| net | converge | ORGANIC A | 
|---|--:|--:|
| webND -d | 5.569548 / 2.9s | **5.652527 (+1.5%) / 1.5s** (5 lvl) |
| science2001 -d | 7.833437 | 7.833731 (+0.004%) |
| air30k | 5.480216 | **6.271833 (+14%)** |

**Fast (~half the time) but quality-poor** — flex-like on air30k. Tuning each layer ONCE going up
never re-tunes the bottom (k=0) as the upper structure settles; converge's quality comes from exactly
those re-sweeps. Confirms Daniel's instinct that the **DOWN half of "bubble up and down" is essential**
— option B. (Also: organic skips screening, worth ~0.4%.)

### F9 — Option B (bubble) + THE DECISIVE CONCLUSION on seeded tuning

`LAB_ORGANIC=2`: at each build height, converge seeded fine+coarse gated refines over all interior
layers (top-down sweeps, fresh seeds since height is fixed) before growing. Fresh back-to-back (webND -d):
converge 5.569548 / 2.91s; A (tune-once) 5.652527 / 1.48s; **B (bubble) 5.651398 (+1.5%) / 4.16s** —
slower than converge AND no better than A. air30k B = 6.271 (+14%). sci2001 B = 7.833731 (≈converge).

**CONCLUSION (resolves options A/B/C/flex/C1/SEED2 all at once):** every *seeded* re-tune — flex, C1
(fine), SEED2 (fine+coarse), organic A (fresh once), organic B (fresh converged) — lands ~1.5% worse on
webND and ~+14% on air30k, regardless of freshness or how much we bubble. The reason is fundamental:
**seeding starts each re-tune inside the current partition's basin and local moves can't escape it;
the columnar's quality comes from the k=0 from-SINGLETONS re-clustering, which re-discovers leaf groups
globally.** This mirrors OO: there the fine/coarse tune is a *polish on top of* from-scratch recursive
clustering, not a replacement — in the columnar, the from-singletons k=0 refine IS that from-scratch
step, so replacing it with seeding loses the discovery.

=> **Do NOT replace from-singletons with seeded tuning** (seeding is quality-limited). **[SUPERSEDED
by F10:** this does NOT rule out the organic/bubble SCHEDULE — with a from-singletons tune the bubble
works and matches converge on the same basin.**]** Keep from-singletons and make it cheap: **gpcache
(bit-exact)**; the knee (now 5e-3) is the quality dial. Deeper speedup: cut the ~46% grandparent CHURN
so gpcache hits more.

### F10 — CORRECTION of F9: bubble works; the fault was my seeded tune (Daniel was right)

F9 concluded too fast. The "no improvement from bubbling" was a **fixpoint artifact of using a SEEDED
re-tune**: a seeded fine+coarse refine at a fixed height reproduces the current partition → the gate
reverts → the bubble is a no-op by construction. That is an implementation flaw, not a property of
bubbling. Diagnosing (adding `LAB_ORGSEED`, `LAB_ORGANIC=2`) showed (webND -d, fresh):

| variant | codelength | lvl | trial | tune accepts |
|---|--:|--:|--:|--:|
| converge screen2 | 5.569548 | 6 | 2.96 | — |
| converge screen1 (superAgg0) | 5.591320 | 5 | 3.11 | 8 |
| B bubble **seeded** (orgSeed=2) | 5.651398 | 5 | 4.51 | 18 (no real climb) |
| B bubble **from-singletons** (orgSeed=0) | **5.589027** | 5 | 6.72 | 15 |
| A once from-singletons | 5.606236 | 5 | 1.76 | 3 |
| **B from-singletons + gpcache** | **5.589027** | 5 | **3.19** (organic 2.66) | 15 |

Findings: (1) **The bubble DOES climb** with a from-singletons tune (5.606→5.589, 3→15 accepts); it was
inert only because seeded re-tunes are fixpoints. (2) **The organic SCHEDULE is valid** —
organic-bubble-from-singletons (5.589) matches/beats converge's from-singletons refine on the SAME
basin (screen1 5.591). (3) The residual gap to converge-screen2 (5.5695) is just **screening** (the
superAgg-1 basin), which organic doesn't do yet. (4) **gpcache is bit-exact here too** and halves the
organic time (5.64→2.66s). (5) Seeded tuning IS quality-limited (the one true part of F9) — but that
rules out *seeding*, NOT the organic/bubble schedule.

Status: organic-bubble-from-singletons+gpcache (5.589 / 3.19s) is competitive but not yet beating
converge-screen2+gpcache (5.5695 / ~2.6s): it lacks screening and its bubble re-converges the whole
stack at every height (wasteful) vs converge's single dirty-set refine. To potentially WIN it needs
(a) screening and (b) a dirty-set bubble (only re-tune what changed) — both plausible. NOT a dead end.

### F11 — Organic built out (screening + dirty-set bubble) + FAIR -N10 verdict

Built option A/B properly: (1) screening (grow superAgg {0,1}, keep best) and (2) a dirty-set bubble
(only re-tune layers a change touched, not the whole stack each height), with from-singletons tuning +
gpcache. Single-trial webND -d: organic-full = **5.569703 / 6 lvl** (matches converge 5.569548,
internal==materialized) — so screening closed the quality gap and the schedule is fully valid.

Fixed a real bug for the comparison: the k=0 gpcache is keyed on (leaf-set, exit) but the sub two-level
also depends on m_seed → cleared it per trial at the top of optimizeColumnar (was bypassed on the
organic path), so -N is correct.

**Fair -N10 (best-of-10 codelength + total wall time, Daniel's methodology):**

| network | converge+gpcache | organic-full |
|---|--:|--:|
| web-NotreDame -d | **5.567412 / 27.6s** | 5.569674 / 69.6s |
| air30k (memory) | **5.472519 / 7.2s** | 6.229949 (+14%) / 9.6s |
| science2001 -d | **7.833437 / 4.4s** | 7.833437 / 7.7s |

**VERDICT (rigorous, not premature): converge+gpcache beats organic-full on every net** — equal-or-
better best-of-10 AND 1.7–2.5× faster; organic is catastrophic on memory (+14%). Why organic loses: it
does FAR more from-singletons re-clustering (screening × dirty-bubble re-tuning k=0 at *every* height ≈
heights×2 passes) vs converge's single post-build refine (~3 k=0 sweeps); gpcache absorbs the unchanged
share but not the excess. And best-of-N helps converge MORE (its trials are seed-diverse: best-of-10
5.5674 vs single 5.5695; organic's dirty-bubble converges to near the same optimum each seed, best-of-10
5.5697 ≈ single). So interleaving tune-into-build is a valid algorithm but strictly more work here with
no quality upside — build-then-refine is the more efficient schedule.

**Net of the whole A/B/C arc:** the organic/bubble idea was NOT a dead end (F9 was wrong; the bubble
works with a from-singletons tune, F10) — but measured fairly it doesn't beat converge (F11).
[**Note:** this section said "ship gpcache (C)" — SUPERSEDED by F13: gpcache is net-negative at the
shipped knee. The shipped win is the knee alone.]

### F13 — gpcache is a SUBSTITUTE for the knee, and NET-NEGATIVE at the shipped default (dropped)

Productionized gpcache (per-instance cache, always-on k=0 base, cleared per trial) and re-verified it
**bit-exact** on all nets. But measuring at the *shipped* knee (5e-3) instead of the stale 1e-3 exposed
that gpcache no longer helps and mostly hurts (webND -d, -N10, fresh):

| knee | gpcache OFF | gpcache ON |
|---|--:|--:|
| 5e-3 (default), run 1 | 26.0s | 33.2s |
| 5e-3 (default), run 2 | 29.1s | 28.8s |
| 1e-3, -N10 | 37.0s | 30.9s |
| air30k 5e-3, -N10 | **6.7s** | **8.0s** (+20%) |

**gpcache and the knee are substitutes, not complements.** gpcache accelerates the k=0 *re-runs*; the
knee (5e-3) cuts sweeps from 3→2, so there is ~1 re-run left — not enough to repay the cache's build/
hash/store overhead. Net: neutral-to-slightly-negative on webND, consistently **slower on shallow +
memory nets** (1 sweep → cache built but never reused = pure overhead). gpcache only wins at a tight knee
(1e-3, 3 sweeps: −17%) or full convergence. Since the default is 5e-3, **gpcache is not worth shipping**
— reverted. The earlier "gpcache −15% bit-exact win" (F6/F11) was real ONLY at 1e-3, which is no longer
the default. The KNEE captured the win more simply and made gpcache redundant.

Lesson (Daniel's methodology paying off again): measure the candidate against the CURRENT default, not a
stale one. gpcache looked great until benchmarked at the knee we actually shipped.

## RECOMMENDATIONS (priority order)

1. **SHIPPED (committed `36efd697`): raise columnar interior-refine knee default 1e-3 → 5e-3.**
   `ColumnarTwoLevel::m_minRelTuneImprovement`. webND -d: −18-20% trial, +0.05-0.10% cl (seed-stable);
   every other benchmarked net bit-identical. One-line change, contract tests pass. **This is the win.**

2. **gpcache — DROPPED (see F13).** Bit-exact and −15% at knee 1e-3, but a substitute for the knee;
   net-negative at the shipped 5e-3 (neutral on webND, −20% slower on shallow/memory nets). Not shipped.
   Only revisit if a tight-knee / full-convergence fast path is wanted (then it helps). Lab prototype
   under `LAB_GPCACHE` in `scratchpad/wt-exp`.

3. **flex / `-F`: keep as a webND-specific fast dial, not a general default.** Catastrophic on memory
   (air30k 6.306 vs 5.480). ALSO: its `refineBottomWithinParents` is UNGATED (accepts base-proxy gains
   that wreck the memory objective) — worth gating on the true hierarchical codelength so `-F` is at
   least safe (not necessarily good) on state nets.

4. **Memory/meta follow-up (separate from base speed):** gated interior refine + coarsening interact
   badly on air30k — build+coarsen alone (5.4776) beats interior+coarsen (5.4802). Lead: for
   correction-active objectives, run coarsening after interior refine (or gate on post-coarsen
   codelength, or skip interior). Verify on more state nets/seeds.

5. **Architecture (E):** flex == screen1 + maxK=0 (proven bit-exact). Unify optimizeFlexible /
   optimizeColumnar / refineBottomWithinParents / refineLayerWithinGrandparent into ONE configurable
   refine(layers, screenCount, seedPolicy, acceptPolicy, stopPolicy); removes duplication, exposes the
   speed/quality dial continuously (flex, knee-5e-3, converge become presets).

### Rejected / already-done (with evidence)
- **B1 incremental gate** (recompute+copy only touched levels): scratched — gated mode makes only ~16
  refine calls, copy+recompute total ~0.05s. Only mattered in degenerate ungated (2012 calls).
- **C1 seed re-runs from current**: works but +0.27% cl for −34% refine on webND — inferior to the knee
  (which is +0.06% for similar speedup and free). Local fine-tune can't repartition a changed grandparent.
- **D1 queue-based local moving**: `moveLoop` already uses a per-unit dirty-set. Done.
- **D2 interleave build+refine / adaptive scheduler**: reasoned no fundamental gain — every layer refine
  that runs is productive (gate rejects non-improving ones), so re-runs aren't "wasted"; the only waste
  is grandparent-granularity → that's rec #2, not scheduling.

---

### F14 — Review pass over the branch tip (36efd697): every claim below tested

Contract baseline green (`ctest -L columnar`, 4/4 suites). Review worktree with env-gated
prototypes: `scratchpad/wt` (session 44f91a64…): `COL_FLEXCOARSEN`, `COL_FLEXGATE`,
`COL_SEEDINPUT`, `COL_MAXK`.

**1. SHIP-WORTHY: `-F` + the coarsening loop fixes the memory catastrophe outright.**
`optimizeFlexible` never runs `mergeLeafModulesWithinParents`/`refineTopLayer` — but those are
module-level (cheap), and the merge is exactly what closes the mem gap in converge. Appending
converge's coarsening loop to `-F` (`COL_FLEXCOARSEN=1`):

| net | -F shipped | -F + coarsen | reference -C |
|---|--:|--:|--:|
| air30k -N10 best-of | 6.229949 / 12.2s | **5.472519 / 10.9s** | 5.472519 / 17.2s |
| air30k seeds 1/42/123 | 6.20 / 6.31 / 6.31 | 5.4707 / 5.4810 / 5.4802 | 5.4802 (s123) |
| meta-lazega s123 | 6.079528 | **6.060559** (== -C) | 6.060559 |
| webND/sci2001/netsci/polblogs/powergrid | — | bit-identical or better (sci2001 s1 −0.002) | time flat |

`-F` becomes safe on memory/meta nets at zero cost — and on air30k it now EQUALS converge's
best-of-10 at 37% less time. Supersedes rec #3's gating idea, because:

**2. The "ungated refine" fear never fires (rec #3 corrected).** Instrumented `-F`: 0 worsening
refines retained in 171 runs (7 nets × up to 20 seeds); internal == materialized everywhere. The
air30k gap was 100% the missing coarsening stage, not acceptance policy. A revert-gate
(`COL_FLEXGATE=1`) is bit-exact and time-neutral (webND ±3%) — fine as defensive hardening, but
it fixes nothing observable.

**3. rec #4 REFUTED — the F3 "interior refine hurts on memory" was a seed-123 artifact.**
F3's exact numbers reproduce on seed 123 (5.480216 vs 5.477628 ✓), but: air30k 5 seeds → default
(with interior refine) wins 4/5 (e.g. s1 5.4707 vs 5.4942, s999 5.4655 vs 5.4884); 3 air30k
sample nets × 3 seeds → default wins 6/9, and its losses are ≤0.003. Interior refine HELPS
memory nets on average. Drop rec #4.

**4. Soft `--cluster-data` is silently DISCARDED by `-C` — real regression vs OO.** air30k with
the OO tree (5.394367) as seed: OO improves it to 5.3899; `-C` returns 5.4802 — worse than its
own input, no warning. Prototype (`COL_SEEDINPUT=1`): rectangularize the input tree to the MODE
depth (truncate deeper paths = clean coarse-graining; repeat-finest padding only for shallower),
seed via `seedHierarchyFromLeafPaths`, `refineHierarchy`, keep best-of vs the search →
**5.395136 in 1.2s** (vs 5.4802 unseeded). Caveat: deep ragged seeds embed poorly (webND OO tree,
depths 8–12: rectangularized eval 6.38 → refined 5.622, correctly loses to search 5.5728, ~2s
wasted) → production wants a distortion guard (skip when rectangularized eval ≫ the input's OO
codelength) or native ragged-stack support. Related gap: because `seedHierarchyFromLeafPaths`
requires a rectangular tree, `evaluateColumnarPartition` falls back to OO for MOST real trees —
the columnar stack evaluation is under-exercised in the wild.

**5. `-C` silently overrides `--two-level`.** ninetriangles `-C -2`: 3 levels / 3.3858 vs OO
`-2`: 2 levels / 3.5178. Warn, or honor it — the core has `optimizeTwoLevel`, wiring is easy.

**6. Knee/-T wiring edges (webND -d, s123).** Explicit `--tune-iteration-relative-threshold
1e-5` is silently IGNORED (wiring compares against the OO default instead of checking the flag
was passed — use `Config::parsedOptions`): 1e-5 → 5.572794/2.13s (== default), 1e-3 →
5.569548/2.71s, 0 → 5.569548/2.69s. And `-F` ignores `-T` entirely (`-F -T1` == `-F`).

**7. `--entropy-corrected` reporting mismatch — PRE-EXISTING OO bug, inherited.** jazz `-C`:
internal 6.918423 vs materialized 6.935382; delta == (n−k−1)/(2D) exactly (n=198, k=11, D=5484).
BOTH engines' `--no-infomap` eval of the same tree = 6.918423 (columnar agrees with canonical).
Master reproduces the same search-vs-eval gap OO-only (ninetriangles 3.826931 vs 3.794880). File
upstream; not branch-introduced.

**8. Composed objectives report the wrong number.** meta+bias `-C`: the search optimizes
6.084055 (base+meta+bias) but the reported Best codelength is 6.060559 — the OO tree eval is
meta-only (single-inheritance can't compose). Report `columnarL` when >1 correction is active.

**9. Otherwise clean.** Parity (internal==materialized) at `-C` AND `-C -F`: states ×3 fixtures,
multilayer, meta (rate 1/3), recorded teleportation (fixture + sci2001 -d) ✓. Degenerate inputs
(single node, pair, self-link only, disconnected, star) exit 0 with sane codelengths ✓. `-N`
trial selection uses the materialized codelength → safe. Minor: `--columnar` help text is stale
("Base map equation only for now"); the contract suite never exercises `-C -F` (manual matrix
above covers it for now).

**Priority:** ship #1 (flex coarsening); fix #6 (parsedOptions gate) + #5 (warning); #4 as a
follow-up feature; #8 reporting; update recs per #2/#3; #7 as an upstream issue.

---

### F15 — BUG (shipped branch 36efd697): `-C` best-of-N returns a NEGATIVE codelength on politicalblogs

Surfaced by running the fuller benchmark set at `-N10` (best-of-N, as Infomap is normally
run). `-C -d -N10` on `networks/db/politicalblogs.net` reports **Best codelength −0.578** —
an impossible value (map-equation codelength is ≥ 0). Undirected is worse: **398/500 trials**
materialize negative. Reproduced on the plain shipped `./Infomap` (not a worktree artifact).

**Localized (not fully root-caused):**
- The **columnar core is correct** — the internal codelength is always sane (~6.74–7.05 across
  all 500 trials, never negative). Only the **materialized** value (`m_hierarchicalCodelength`,
  what trial-selection AND output use) is corrupt.
- **Cross-trial contamination, proven:** engine seed 914636141 → internal 7.054 / materialized
  **7.054 in isolation** (`COL_FORCE_SEED`, `-N1`), but internal 7.054 / materialized **−0.544**
  when it runs as trial 2 of `-N10`. Identical seed, identical partition, different
  materialization ⇒ residual state from a prior trial.
- **Trigger = 2-level results.** Every negative is a 2-level materialization (233/233 in a 300-run
  sample); every multi-level materialization is fine. `initTree` routes `maxDepth==2` paths to a
  DIFFERENT path — `initPartition(modules, hard=false)` → `setActiveNetworkFromLeafs` →
  `consolidateModules(false)` → `m_hierarchicalCodelength = getCodelength()` — which returns a
  corrupt value once a prior (3-level) trial has left the OO optimizer/tree in a dirty state.
  The 3-level branch (the multi-level tree builder + `aggregateFlowValuesFromLeafToRoot`) is fine.
- **Not** self-loops (stripping politicalblogs' 13 self-loops: still 413/500), **not** isolated
  nodes (none), **not** the OO engine (OO `-N100` clean, 6.767). Clean on webND/sci2001/netsci/
  powergrid/air30k across 100–500 trials — politicalblogs is the reproducer (its base-search
  optimum is often exactly 2-level, so it hits the buggy branch far more than the others).

**Impact:** any `-C -N>1` run whose per-trial optimum is 2-level, after at least one 3-level
trial, can select a garbage negative partition and write it out. A notes generality-check network
(politicalblogs) is affected — the `-N1` numbers in F1/F5 are fine; the best-of-N numbers are not.

**Fix directions (pick one; both cheap):**
1. **Trust the core.** `columnarPartition` already has the correct value in `columnarL`; set
   `m_hierarchicalCodelength = columnarL` instead of re-deriving it from the materialized OO tree.
   The tree materialization should decide *structure* for output, not *codelength*. One line; also
   removes the composed-objective mis-report (F14 #8) as a side effect. Downside: masks the
   underlying tree reentrancy (worth a defensive assert `materialized ≈ columnarL`).
2. **Fix the 2-level reentrancy** in `initTree`/`initPartition(modules,false)` (reset the optimizer
   state `getCodelength()` reads). Correct at the source but a deeper change.

Recommend #1 + an assert, and file #2 as a follow-up. Prototype knob for isolation:
`COL_FORCE_SEED` in `scratchpad/wt`.

---

### F16 — Two fixes IMPLEMENTED on the branch + the fuller benchmark verdict (2026-07-18)

Implemented both fixes directly on the branch working tree (built, contracts pass, `-C` bit-exact):

**(A) Report the core's codelength, not the reconstructed tree's (fixes F15).** `columnarPartition`
now sets `m_hierarchicalCodelength = columnarL` after `initTree` (keeping the tree only for output
structure), instead of trusting the OO `getCodelength()` recompute. politicalblogs `-C -d -N10`:
**−0.578 → 6.740693** (sane; the two 2-level trials now report their true 7.03/7.05 and are
correctly not selected). Every other net unchanged. The `-vv` log still prints both (`codelength X,
materialized Y`) so the underlying 2-level `initPartition` reentrancy stays visible for a later
proper fix. Also fixes F14 #8 (composed meta+bias now reports the augmented objective).

**(B) `-F` includes the coarsening loop by default.** Extracted a shared `coarsenModules(L, maxSweeps)`
(merge + gated top-regroup, the converge search's second phase) and call it from both `refineHierarchy`
(byte-behavior-identical; `-C` verified bit-exact on science2001/powergrid/air30k/malaria/netsci) and
`optimizeFlexible`. `-F` now matches `-C` on memory/meta/multilayer (air30k 6.230→5.4725, malaria
7.489→7.4445, lazega-meta 6.053→6.0346) and is a no-op on base nets.

**FULLER BENCHMARK (all 11 nets, best-of-10, codelength+time+top+levels) — the `-F` verdict flips.**
With the knee in `-C` and coarsening now in `-F`, **`-F` is dominated by `-C`**:
- Quality: `-F` ties `-C` on memory/meta/multilayer/shallow-directed, but is WORSE on the base
  hierarchy nets (netsci +0.3%, powergrid +0.5%, webND +0.9%) — it skips interior refinement.
- Speed: `-F` is NOT faster. Equal on webND (24.5 vs 24.5s) and powergrid; SLOWER on science2001
  (6.0 vs 4.9s), malaria (8.8 vs 6.3s), air30k (7.7 vs 6.7s) — its repeated `refineBottomWithinParents`
  costs more than `-C`'s knee-limited refinement. The knee (F5) erased the ~30% webND speed edge that
  was `-F`'s original justification (F1).
- => **`-C` stays the default; `-F` is at most a "leaner/shallower map" dial, no longer a speed dial.**
  The old "`-F` is ~30% faster" claim (F1, pre-knee, single-trial) is stale.

Updated `benchmark-networks.md` (paths/type/flags for all 11 + malaria as the multilayer example) and
`columnar-pr-performance-section.md` (nested Meta/OO/columnar table + full `-F` vs `-C` table). Fixes
NOT committed (awaiting review); prototypes/knobs remain in `scratchpad/wt`.

---

### F17 — `-F`'s repeated bottom re-partition was wasted; single pass restores its speed niche

Daniel asked whether `-F` needs the costly repeated bottom re-partitions. Measured: `optimizeFlexible`'s
`for (iter<8) refineBottomWithinParents()` loop runs **exactly 2 iterations on every net**, and the 2nd
never improves — it only detects convergence at full O(n_leaves) cost. **It is provably idempotent:**
`refineBottomWithinParents` keeps every leaf inside its level-2 grandparent, so the leaf-set per
grandparent is invariant; re-partitioning the same leaf-sets within the same grandparents from singletons
with the same seed reproduces the partition (same argument refineHierarchy already uses for a single
interior level). Replaced the loop with a **single call** — bit-identical on all 11 nets (verified
cap=1 vs cap=8), ~25–35% faster on the deep/memory nets.

**This REVERSES F16's "`-F` is dominated" verdict.** With the single-pass bottom refine (fair same-session
best-of-10):

| net | -C cl / time | -F cl / time |
|---|--:|--:|
| web-NotreDame -d | 5.572794 / 27.4s | 5.624483 / **20.1s** (+0.9% cl, **−27% time**) |
| powergrid | 4.749076 / 0.34s | 4.772177 / 0.20s (+0.5%, −40%) |
| netsci | 4.051868 / 0.07s | 4.064284 / 0.06s (+0.3%) |
| science2001 -d / air30k / malaria / lazega-meta / multilayer / politicalblogs | (ref) | **ties -C on cl AND time** |

So `-F` is a genuine speed/quality dial again: on nets with real hierarchy it trades a fraction of a
percent of codelength for a faster, leaner, shallower map; elsewhere it matches `-C` outright. `-C` stays
the quality default. (F16's "no faster / dominated" was measured BEFORE this optimization — superseded.)

Net of F14–F17, three branch changes implemented + verified (contracts pass, `-C` bit-exact): (A) report
`columnarL` not the reconstructed-tree codelength (fixes the negative-codelength bug F15); (B) `-F` runs
the coarsening loop (safe on memory/meta/multilayer); (C) `-F` bottom refine is a single idempotent pass
(faster). Not committed — awaiting review.

---

### F18 — `-2` wired (PR #823) + the two-level benchmark + the memory-objective diagnosis (2026-07-18)

**Gap closure got organized:** flag-by-flag audit of the `-C` dispatch vs the OO path → tracking issue
#832 with sub-issues #824–#831 (soft cluster-data discarded; -T/-Tr wiring edges → fixed in PR #833;
inert core-loop knobs; dead search-shaping flags + missing one-level fallback; regularized-multilayer
correction deferred; `-C -F` untested in CI; upstream entropy-corrected mismatch; 2-level initPartition
reentrancy root cause).

**`-2` wired (PR #823, branch columnar-two-level):** `optimizeTwoLevelStack()` = full `optimizeTwoLevel`
materialized as a 2-level stack (so `hierarchicalCodelengthFromStack` / `coarsenModules` / `toNodePaths`
apply) + the module-merge coarsening. First cut on air30k: **+3.9% vs OO -2 AND 2.1× slower** — the only
bad net in the 11-net two-level table (base/meta/multilayer tie-or-beat OO, up to −83% time; full table
in columnar-pr-performance-section.md).

**Profile (air30k -2 -C, s123):** pass 1 (13k-leaf move loop) 0.56s → agg converges at **K=1353**
(aug 6.696) — the base-driven aggregation stops far too fine for the memory objective; fine-tune barely
helps (6.676); `coarsenModules` carries the whole memory coarsening **K 1344 → 328** (6.676 → 5.627).
Greedy pairwise merges are a weak optimizer vs OO's coarse-tune (module moves under the true mem
objective): OO -2 = 5.412.

**Shipped fix (2nd commit on PR #823): interleave a seeded gated leaf fine-tune with the merge** until
the pair stops improving. The merge reshapes modules far from where the leaf loop last saw them, so
re-tuning inside the merged structure recovers most of the gap and enables further merges:
air30k -N10 5.6049 → **5.4596** (gap +3.9% → **+1.22%**); lazega meta 6.0346 → **6.0212** (+0.06% vs OO);
malaria unchanged-to-better; base nets bit-exact (gate: loop only enters when the merge improved, which
the base objective's no-op merge never does). ~4 rounds to converge on air30k.

**Remaining lead (the principled fix, not shipped): module-level correction state.** Consolidate
per-unit (physical → flow) aggregates in `consolidateToNextLevel` so module-level move loops compute
true augmented deltas — makes the aggregation trajectory itself objective-aware. Expected to close both
the residual -2 gap (+1.22%, and the +58% time — today's leaf-heavy machinery re-tunes 13k leaves where
OO moves a few hundred modules) AND likely the hierarchical air30k gap (+1.5%). Related smaller lead:
try a seeded bottom re-tune after `coarsenModules` in `refineHierarchy` (the -2 result suggests the
"refine-after-coarsen always reverts" note only holds for the *interior* refine, not a seeded leaf
re-tune).

### F19 — Module-level corrections (PR #835): single-strategy verdict, alternation rejected (2026-07-21)

**The fix from F18's lead, shipped:** Mem/Meta maintain per-unit sparse attribute aggregates
(`setUnits` after each `consolidateToNextLevel`, `resetUnitsToLeaves` after aggregation), so
`moveDelta`/`applyMove`/`proposeMoveTargets` work on aggregated units and the module-level passes of
`optimizeTwoLevel` descend the true augmented objective. Per-pass selection reuses the move loop's
incrementally tracked correction total (`m_lastCorrection`); corrections without module-move support
(Lossy, the #827 K-bias) drop out of module passes and are recomputed per pass, exactly as before.

**Single-strategy matrix (the decisive experiment; seed 123, -N10, per-trial codelengths inspected;
"off" = base-only aggregation ≡ the branch tip, verified bit-exact):**
- air30k `-2`: off 5.4596 (+1.22% vs OO) → on **5.3953 (+0.03%)**, and on is *faster* (3.8 vs 5.4s).
  The families form disjoint quality bands ~1% apart: **every** objective-aware trial (worst 5.4055)
  beats **every** base-only trial (best 5.4596).
- air30k `-d --regularized` `-2`: off **6.0118 (+7.8% vs OO)** → on **5.5793 (+0.05%)**. The prior
  flattens the base link-flow signal, so steering aggregation by base-only deltas strays completely —
  the strongest evidence that base-only aggregation optimizes the wrong objective on memory nets.
- malaria: the mirror image — every objective-aware trial worse than the base family's best
  (`-2` 7.4450 → 7.4743, `-C` 7.4445 → 7.4789; both still beat OO by ~0.4%). The known overshoot:
  greedy module-level gains reach a coarseness the fine-tune + gated merges cannot split apart.
- lazega (meta): best-of-10 unchanged; per-trial the module-aware trials only ever improve.
- hierarchical air30k `-C`: 5.4725 → 5.4652 (−0.13pp only) — confirms the +1.3–1.6% hierarchical gap
  is the *separate* structural flat-optimum problem (F-map (b)), not a correction-participation one.
- Base networks (incl. web-NotreDame): no module-move-capable correction → bit-exact, full-set verified.

**Alternation evaluated and REJECTED.** A per-trial strategy alternation (even trials objective-aware,
odd base-only, best-of-N picks the family) was prototyped as a workaround for the malaria overshoot.
The single-strategy data killed it: it halves the sampling of the winning family (alt best ≥ pure-on
best on every net where pure-on wins), costs time (objective-aware trials are the *fast* mode — the
coarsening happens in cheap module passes instead of the merge-scan + re-tune tail), carries a second
search path, and hides the real defect. Decision (Daniel): ship pure objective-aware as the only
strategy and accept malaria +0.4% as a known limitation until the **split operator** (the subdivision
half of OO's coarse-tune) exists — that is the principled fix, and with it the overshoot argument for
base-only aggregation disappears entirely.

**Seeding dependency settled (#824):** pass acceptance scores the composed leaf partition with the
exact augmented objective, so a seeded solution can never be *replaced* by an augmented-worse one even
without module-level corrections — but improving *from* a seed at coarse scale needs them: base-only
module passes only explore base-improving directions (the 7.8% regularized number measures how wrong
that is). Soft cluster-data seeding on memory networks therefore depends on this PR.

### F20 — Coarse-tune done right: trajectory repair + winner deep repair (PR #890, 2026-07-21)

**The naive split operator failed the marginal-trade rule.** First cut (per-trial: pass-1-block
pieces + from-singletons pieces, interleaved with merge+retune): malaria `-2` 7.4743 → **7.3898**
(−1.55% vs OO) but 2.5 → 8.9s — rejected (Daniel: marginal score wins may only cost marginal time;
a 3× slowdown means find a better algorithm). Trace (env-gated timers, cumulative over -N10):
malaria split 4.05s of which **from-singletons re-derivation 3.17s** — 53 fresh attempts, 43
accepted (the keep-while-improving gate never closes), 1 869 memo misses because every accepted
leaf re-tune perturbs most modules' leaf sets; reg the mirror image (attempt cost: ~2 500-piece
levels rebuilt 104×). Root cause: the post-hoc operator re-computes, repeatedly and after fine-tune
has smeared the boundaries, granularity the aggregation itself already computed and threw away.

**Fix 1 — in-trajectory descending repair (every trial, ~free):** retain each aggregation pass's
unit Level + leaf composition (gated on module-move corrections; base nets pay nothing) and repair
right after aggregation converges, BEFORE fine-tune: the retained levels still nest exactly inside
the final modules, so re-sorting each granularity (coarse → fine, skipping the final pass's own
fixpoint) is a seeded move loop per level with zero derivation, zero intersection, zero
aggregateLevel (the Levels are kept, not rebuilt). Scoring == runPass (the node-flow term is pinned
to the leaf constant, so codelengths compare across granularities). Ladder-only `-2`: air30k
5.395254 → **5.393493/3.53s** and reg 5.579318 → **5.575735/3.42s** — both beat OO *and* run faster
than the pre-split tip (strict win-win); malaria neutral (its winning cuts cross trajectory-unit
boundaries — the trajectory cannot propose them).

**Fix 2 — deep repair of the winner (once per run):** the from-singletons discovery is real,
irreplaceable work on malaria — so spend it once, on the best-of-N partition, not inside every
trial. RunSession hook after the trial loop: seed a two-level stack from the best tree
(`seedHierarchyFromLeafPaths`), run the split interleave (`deepRepairTwoLevelStack`), keep if
better. Deterministic in serial AND parallel-trial modes (no cross-trial gating — that would make
results depend on completion order); repair seed derived from the config seed; cost amortizes with
-N. Measured (`-2`, s123 N10): malaria **7.422255/3.6s** (−1.12% vs OO at −58% time), air30k
**5.392623/3.9s** (beats OO), reg **5.575409/3.8s** (beats OO), lazega **6.017860269 == OO
exactly**. Basin-count ladder for malaria: 1 repaired basin → 7.422, ~3 basins (threshold sim) →
7.404, all 10 → 7.390 — a k-best-trials repair variant is the known lever if the last 0.4% ever
matters.

**Hierarchical finding:** the trajectory repair runs inside `optimizeTwoLevel`, so all
within-parent sub-optimizers inherited it — and `-C` results barely moved (malaria `-C`
bit-identical, air30k/reg ±0.01%). The hierarchical overshoot therefore forms in the **enter-flow
up-build**, not the sub-optimizer aggregations: the flat candidate (+ pass-1 sharing) stays the
hierarchical half of #889 and would import every `-2` number above into `-C` where flat wins
(malaria 7.479 → ~7.42, air30k 5.466 → ~5.393).

**Verified:** full 13-config × {`-2`, `-C`, `-C -F`} differential vs the branch tip — the only
changes are the four `-2` improvements and the ±0.01% hierarchical corr-net shifts; every base
network (web-NotreDame included), pref-25 and multilayer bit-exact; `-F` untouched by the
`subClusterLeaves` factoring; C++ suites pass; repaired runs deterministic (re-run bit-identical).

**F20 addendum — per-feature attribution + single-trial cost (per the tightened reporting protocol).**
Codelength attribution (exact): the trajectory repair carries most of air30k (−0.033% of −0.049%)
and reg (−0.064% of −0.070%) at neutral-or-negative time (its sweeps are offset by cheaper
merge/retune tails); the winner deep repair carries ALL of malaria (−0.70%) and lazega (→ exact OO
tie). Deep-repair cost from the timing registry (`--timing-json`, N10): malaria 0.71s, reg 0.22s,
air30k 0.15s, lazega ~0 — total run vs tip, interleaved same-session: malaria +17%, air30k +4%,
reg −9%. **Single-trial (`-N1`): `deep_repair_s` ≈ 0.00s on all four** — a barren basin rejects
cheaply (piece aggregation + one settled sweep per source), so the post-trial pass does not
penalize single-trial runs on this set. One honest wrinkle: malaria `-N1` lands +0.005% worse
(7.525581 → 7.525940) — the trajectory repair changes the trial's downstream trajectory and
per-trial results are not monotone (best-of-N is what improves); the repair itself is gated and
never worsens its seed. Cross-session wall clocks proved misleading during this work (±20% between
back-to-back runs; the earlier "ladder faster than tip on air30k" was session drift) — the timing
registry's internal split is the reliable instrument for feature costs.

### F21 — Flat-first trials: the flat candidate lands (#889 hierarchical half, closes #834) (2026-07-21)

The `-C` overshoot forms in the enter-flow up-build (F20): on networks whose optimum is
(near-)flat with many modules, no interior refinement reaches the flat basin from the fine-blocks
build. Daniel's framing — alternate trials, "every second trial run the two-level algorithm as
seed" — is what shipped, after two design iterations driven by the marginal-trade rule:

1. **v1 (rejected): unconditional flat pipeline every even trial.** Quality landed immediately
   (air30k `-C` 5.4657 → 5.3937, beating OO), but web-NotreDame paid +30% wall for *zero* gain —
   five full `-2` solves on a network whose flat optimum is +21% worse than its hierarchy. Pure
   loss on hierarchy-winning nets = the same failure mode as the per-trial split operator (F20).
2. **v2 (shipped): probe-gated flat trials.** The even trial first runs the full aggregation
   *without* the leaf fine-tune (`optimizeTwoLevel(0, false)`) — module-level cost — and reuses
   its pass-1 blocks (`m_leafBlocks`) as the fine-blocks bottom for the regular strategy screen,
   so no second leaf sweep. Only if the probe lands within **0.5%** of the fine-blocks post-build
   codelength does the trial complete the leaf-level flat pipeline (deferred fine-tune to
   convergence + the optimizeTwoLevelStack merge↔retune interleave, factored as
   `completeFlatFromAggregation`), add the flat-bottom up-builds to the screen, and keep the flat
   stack as a gated candidate against the refined winner.

**The probe separates perfectly** (est/build, `COLUMNAR_DEBUG` print): every true flat-winner
≤ 1.000 (pref-mods 0.63, reg 0.80, air30k 0.84, malaria 0.88, polblogs 0.96, jazz 0.996, lazega
0.995, multilayer 1.000), every true flat-loser ≥ 1.008 (science2001 1.0079, netsci 1.034,
powergrid 1.10, web-NotreDame 1.18, ninetriangles 1.04). Margin 0.5% sits in the gap; the
initial 2% margin let science2001 through as the lone false positive (+36% wall for nothing).
Key asymmetry behind the tight margin: post-build refinement gains far more than the flat
completion does (air30k build 6.54 → refined 5.47; flat est 5.47 → completed 5.39), so a
generous margin only buys false positives.

**Winner deep repair extended to hierarchical runs**: the once-per-run repair now also fires when
a `-C`/`-F` winner is two-level-shaped (all tree paths length 2 — a flat trial won outright);
deeper winners untouched. This carries malaria `-C` 7.4743 → 7.4223 (repair = 0.50s of the 3.6s
run by the timing registry) and lazega to the exact OO tie 6.01786. air30k/reg winners are
3-level flat-bottom builds, so the repair correctly skips them.

Results (`-N10 -C`, per-feature attribution in the perf section): air30k 5.4657 → **5.3937**
(beats OO 5.3940 — #834's hierarchical residual closed), reg 5.6624 → **5.5751** (beats OO),
malaria 7.4789 → **7.4223** (beats OO by 1.1%), jazz + lazega → exact OO ties, pref-mods −2.63%
(8.4608 → 8.2384; OO 7.9280 keeps the lead — leaf-only bias, #827), polblogs −0.002%. `-F` gets
identical wins (flat trials wired in both entries); `-F` now ties `-C` on 10/13 configs.
**Nothing got worse**: `-2` bit-exact everywhere, `-N1` bit-identical on all 13 × {`-C`,`-C -F`}
(first trial stays hierarchical-first per Daniel's ordering), OO untouched.

Cost (interleaved same-session, the only wall numbers to trust — this session drifted +60% on
OO NotreDame): air30k +39%, reg +61%, malaria +37%, pref-mods +22%; NotreDame / science2001 /
powergrid / netsci unchanged within noise (probe skips). The costed nets are exactly the ones
whose codelength improves 0.8–2.6%; `-C` stays 32–63% faster than OO on all of them.

Determinism: strategy = global trial index parity (identical serial/parallel); repair
post-trial-loop with config-derived seed; re-runs bit-identical. Design lesson recorded: the
probe/gate pattern (cheap same-objective estimate → gate the expensive leaf-level work) is the
reusable answer to "operator X only helps some networks"; compare probes only against references
they can't trivially dominate (an up-build *on the probe's own bottom* is a superset of the flat
stack and always wins — the fine-blocks build is the honest reference).

### F22 — Flat-first, rethought: the redundant leaf re-derivation (#891 revision, 2026-07-27)

**The complaint (Daniel):** F21's flat trials bought their codelength at +22–61% wall — too much.
The rethink started by asking *where that time actually goes*, instead of rationing the flat
search harder.

**Measurement first.** Env-gated CPU timers around each phase of `optimizeColumnar`, accumulated
separately for hierarchical-first and flat-first trials (seed 123, `-N10 -C`, seconds per trial):

| net | hier: bottom / screen / refine | flat: bottom / screen / refine / complete / flat-build |
|---|---|---|
| air30k | 0.37 / 0.10 / 0.16 | 0.46 / 0.09 / **0.59** / 0.14 / 0.01 |
| air30k reg. | 0.14 / 0.13 / 0.13 | 0.29 / 0.14 / **0.60** / 0.15 / 0.01 |
| malaria | 0.22 / 0.02 / 0.22 | 0.21 / 0.01 / 0.00 / 0.06 / 0.01 |
| pref-25 | 0.15 / 0.03 / 0.20 | 0.18 / 0.03 / 0.04 / 0.19 / 0.01 |

`completeFlatFromAggregation` — "the expensive leaf-level pipeline" the whole probe/gate exists to
ration — is **0.14 s/trial** on air30k. The *refinement of the resulting build* is **0.59 s/trial**,
four times as much, and the per-trial trace says it earns nothing: all five air30k flat trials
print `build=5.393664 -> refined=5.393664` (gain 0.0000%), and four of five on reg. F21 had
rationed the cheap half and left the expensive half unrationed.

**Root cause.** `refineHierarchy`'s interior sweep starts at layer 0, and
`refineLayerWithinGrandparent(0)` re-partitions every leaf from singletons inside its grandparent.
On the fine-blocks bottom that pass *is* the hierarchy search — air30k `build=6.5515 -> 5.4732`,
16.5% for 0.10 s. On a flat bottom the leaf partition is already the two-level fixpoint:
`completeFlatFromAggregation` has just run the deferred fine-tune to convergence plus the
merge↔retune interleave. The refine re-solves a problem whose answer it is holding, at full leaf
cost, and reverts. `-F` has the same shape one level up via `refineBottomWithinParents`.

So F21's defect was never "the flat search is expensive". It was **a flat bottom being fed to a
refinement written for an unrefined bottom.**

**Fix (30 lines, `m_bottomConverged`).** Set by `completeFlatFromAggregation`; carried by whichever
build wins the strategy screen (`bestBottomConverged`); cleared at both entry points and when `-F`
falls back to the fine-blocks stack. While set, `refineHierarchy` starts layer 0 clean in its dirty
set, and `-F` skips `refineBottomWithinParents`. Interior layers *above* the bottom still refine,
and the existing neighbour-dirty logic re-marks layer 0 whenever a refine above it is accepted — so
the leaf re-derivation stays reachable exactly when the structure it nests in actually moved.

**Cost of the feature, before and after** (vs the pre-#891 tip; interleaved same-session A/B, each
config repeated 4–5× per binary and reported as the **minimum** observed time pooled over every
repetition — the session carried load average 24–65 and single runs scattered by up to 10 pp, so
the minimum is the only stable estimator. Wall and CPU agree within ~1 pp on every row; the phase
timers above agree with these ratios too):

| config | codelength Δ | base CPU → new CPU | F21 (wall) | F22 (`-C`) | F22 (`-F`) |
|---|--:|--:|--:|--:|--:|
| air30k | −1.32% | 3.68s → 3.92s | +39% | **+6.5%** | +11.7% |
| air30k reg. | −1.53% | 3.52s → 4.13s | +61% | **+17.3%** | +18…21% |
| malaria | −0.76% | 3.37s → 3.34s | +37% | **−0.9%** | +4.1% |
| science2001 pref-25 | −2.63% | 3.26s → 3.42s | +22% | **+4.9%** | +5.7% |
| jazz / lazega / polblogs | −0.20 / −0.28 / −0.002% | ≤0.07s (floor) | — | 0% | 0% |
| science2001 | 0 | 3.17s → 3.22s | ±noise | +1.6% | ~0% |
| web-NotreDame | 0 | 21.19s → 21.07s | ±noise | −0.6% | ~0% |
| powergrid / netsci | 0 | 0.25s → 0.26s / floor | ±noise | +4% (0.01s) / 0% | ~0% |

**Re-checked explicitly for "high cost, no gain" rows and there are none left**: every config the
flat search cannot improve lands between −0.6% and +4%, and the +4% (powergrid) is one hundredth
of a second at the measurement floor. Regularized air30k is the one config with a bill worth
naming, and it is now genuine flat-search work — the probe's aggregation passes (+0.15 s/trial,
expensive there because the tele/regularized corrections ride the module-level passes) plus the
completion (+0.15 s/trial), partly offset by the refine that no longer runs. Individual
repetitions of that row spanned +14% to +25% under load; +17% is the pooled minimum.

**Per-feature attribution** (exact, `-C -N10`): flat-first trials alone carry jazz (→ exact OO
tie), polblogs, air30k (−1.32%), reg (−1.53%), pref-25 (−2.63%) and lazega down to 6.02122; the
winner deep repair carries **all** of malaria (7.47430 → 7.42225, −0.70%) and the last step of
lazega (6.02122 → 6.01786, the exact OO tie). Malaria's flat trials on their own are worth only
−0.06% — and they *reduce* its trial cost, because malaria's flat-bottom builds are two-level
(`lvls=2`), so they skip the interior refine entirely.

**The one codelength change, and what it says about F21's claim.** Regularized air30k at seed 123
goes 5.575137 → 5.576024 (+0.016%): the single flat trial whose leaf re-derivation *did* gain
(0.24%). Seed sweep, `-C -N10`:

| seed | F21 | F22 | OO |
|---|--:|--:|--:|
| 123 | 5.575137 | 5.576024 | 5.575653 |
| 234 | 5.575581 | 5.575581 | 5.573527 |
| 345 | 5.574277 | 5.574277 | 5.573256 |
| 456 | 5.579702 | 5.579702 | 5.574199 |

It fires on **one seed in four**; on the other three the variants are bit-identical and `-C`
already sits 0.02–0.10% *above* OO. F21's "regularized air30k beats OO" was therefore a seed-123
artefact of that lottery ticket, and the honest claim is a tie within seed noise. ~3 s per `-N10`
run for a 1-in-4 chance fails the marginal-trade rule; a winner-only variant would not recover it
either (at seed 123 the *winning* trial is one where the refine gains nothing).

**Verified:** `-N1` bit-identical to the pre-#891 tip on all 13 configs × {`-C`, `-C -F`} (26/26)
*and* identical in cost (the post-trial repair correctly declines: an `-N1` winner is
hierarchical-shaped); `-2 -C` bit-identical on all 13; `-N10` re-runs bit-identical; every `-C` /
`-C -F` codelength identical to F21 except the reg row above.

**Design lesson.** F21's probe/gate rationed the right operator for the wrong reason — it was sized
against the flat completion, which measurement then showed to be cheap. Generalizing:
**every refinement in this engine encodes an assumption about how converged its input is, and
handing it a *more*-converged input than it expects is a silent, full-price no-op.** Worth checking
the same way wherever a new bottom is introduced under an existing refinement.

**F22 addendum — why the hierarchical refinements are not seeded (Daniel's question, measured).**
The seeded-init primitive Daniel has raised repeatedly — OO's fine-tune initialisation: singletons,
then deterministically place every unit back into its old module, then start the greedy loop — *is*
implemented here as `seedAssignment()` (`ColumnarMapEquation.cpp:663`), and it already carries the
`m_deferTerms` optimisation (running plogp terms rebuilt once at the end, one O(K) pass instead of
~12 plogp per placed unit). It has four call sites: the in-trajectory descending repair (`:1143`),
the two-level leaf fine-tune (`:1186`), `splitTopModules` (`:1309`) and `retuneLeavesWithinModules`
(`:1456`) — **all inside the two-level search**. Neither hierarchical refinement uses it:
`refineLayerWithinGrandparent` and `subClusterLeaves` each construct a fresh `ColumnarTwoLevel` and
call `subOpt.optimizeTwoLevel()` with default arguments, i.e. a full from-singletons re-derivation
that discards the partition it was handed. So the gap was real and worth measuring.

Prototyped (env-gated so all variants share one binary): an optional `pass1Seed` on
`optimizeTwoLevel` that replaces pass 1's `initPartition()` with `seedAssignment(seed)`, wired into
both hierarchical refinements — `splitTopModules` deliberately left from-singletons, since
from-singletons discovery is its entire purpose. Full set, `-C -N10`, CPU seconds:

| net | from-singletons (skip variant) | seeded everywhere | Δ codelength | Δ CPU |
|---|--:|--:|--:|--:|
| web-NotreDame | 5.57279424 / 20.64s | 5.62354266 / 17.79s | **+0.91%** | −14% |
| powergrid | 4.74907624 / 0.27s | 4.75626628 / 0.21s | **+0.15%** | −22% |
| netsci | 4.05186752 / 0.02s | 4.05395419 / 0.02s | +0.052% | 0% |
| science2001 | 7.83343660 / 3.19s | 7.83373138 / 2.63s | +0.004% | −18% |
| politicalblogs | 6.74058207 / 0.07s | 6.73939588 / 0.07s | −0.018% | 0% |
| malaria | 7.42225457 / 3.37s | 7.42225457 / 3.00s | 0 | −11% |
| pref-25 | 8.23835056 / 3.43s | 8.23835056 / 3.23s | 0 | −6% |
| air30k | 5.39366442 / 3.85s | 5.39365252 / 3.96s | −0.0002% | +3% |
| air30k reg. | 5.57602419 / 4.11s | 5.57601959 / 4.42s | −0.0001% | +8% |

**Verdict: seeding the hierarchical refinements is a speed/quality dial, not a free speedup.** On an
*unrefined* fine-blocks bottom the from-singletons re-derivation is doing genuine discovery — it is
what turns air30k's `build=6.5515` into `5.4732` (16.5%) — and seeding confines the greedy loop to
the neighbourhood of the fine blocks it was handed. It buys 11–22% on the deep networks and pays
+0.91% on web-NotreDame for it, which is `-F` territory, not `-C` territory. (Under `-F` the same
switch is genuinely mixed: netsci −0.108%, powergrid −0.070%, polblogs −0.018% *better* and faster,
web-NotreDame +0.539% worse. Logged as a lead for the `-F` dial, not shipped.)

**The sharp version of the question — seed the converged flat bottom instead of skipping it**
(seeded only when `m_bottomConverged`; verified to change nothing on the other 11 configs):

| config | from-singletons (#891) | **skip (shipped)** | seeded instead |
|---|--:|--:|--:|
| air30k | 5.393664418 / 5.28s | **5.393664418 / 3.75s** | 5.393652521 / 3.95s |
| air30k reg. | 5.575137160 / 5.20s | **5.576024192 / 4.02s** | 5.576019591 / 4.28s |

A seeded pass is the cheapest possible way to *ask* whether that layer holds anything, and the
answer is 0.0002% / 0.0001% for +5.3% / +6.5% CPU — which is independent confirmation that the
layer really is at its fixpoint, and by the marginal-trade rule not worth buying. The skip stays.
Worth remembering that the seeded variant is the "insurance" option: it proves the claim per run
instead of assuming it, for ~5–6% on the two air30k configs and nothing anywhere else.

### F23 — The refine knee went stale: 5e-3 → 1e-3 (2026-07-28)

**Daniel: "don't assume current convergence thresholds are optimal."** He was right, and the reason is
mechanical rather than a tuning error. F5 raised `m_minRelTuneImprovement` 1e-3 → 5e-3 on the
measurement that web-NotreDame converged in **3** interior sweeps with the 3rd worth +0.06%. It now
takes **5.5 sweeps (max 7)** and the truncated tail is worth **0.111%**. The constant never changed;
what it truncates did, as #835/#890/#891 reshaped the search around it. F13 is the companion evidence
for how load-bearing this one number is: gpcache was −15% at knee 1e-3 and net-negative at 5e-3, i.e.
an idea was rejected because of where the knee happened to sit.

**Equal-CPU-budget is the decisive framing, and it had never been run.** F5 and F13 both tuned at a
fixed trial count. For a best-of-N search that is the wrong axis — a looser knee makes each trial
cheaper, so at fixed CPU you can buy more trials. Measured on web-NotreDame (seed 123), the shipped
knee is off the Pareto frontier at **every** budget:

| CPU | frontier config | codelength | 5e-3 at the same CPU |
|---|---|--:|--:|
| 3.4s | R=1e-3, N=1 | 5.569547986 | N=1 → 5.572794236 |
| 20.0s | R=0, N=6 | 5.567696152 | N=10 (22.7s) → 5.572794236 |
| 25.2s | R=1e-3, N=10 | 5.567411908 | N=13 (26.9s) → 5.572723204 |
| 32.0s | R=0, N=10 | 5.566609295 | N=16 (32.1s) → 5.572723204 |

**R=1e-3 at N=1 (3.38s) beats R=5e-3 at N=20 (39.9s)** — a twelfth of the CPU, 0.06% better. Going
N=10→20 at the shipped knee costs +75% CPU for 0.0013%. Mechanism: per-trial spread is ~0.13%, but
refinement shifts the whole trial *distribution* down, so R=0's median trial beats R=5e-3's
best-of-10. Extra trials cannot reach where a deeper refine goes. (Follow-up deferred per Daniel:
master's `--converge` adaptive-trial feature is the right lever for reclaiming that budget, and it
composes — trials plateau long before refinement does.)

**Shipped: 1e-3** (Daniel's pick, "being at the pareto frontier seems best"). R=0 was the other live
option (full −0.106% for +47% CPU) and stays documented as the higher-budget frontier point.

**Verified serially at the merge tip, interleaved, min-of-3, full 13 configs × {`-C`, `-C -F`}:**

| config | 5e-3 | 1e-3 | Δ cl | CPU | wall | lvls |
|---|--:|--:|--:|--:|--:|--:|
| web-NotreDame `-C` | 5.57279424 | **5.56741191** | −0.0966% | 23.38→25.42s (+8.7%) | 25.74→26.10s | 6→6 |
| powergrid `-C` | 4.74907624 | **4.74650715** | −0.0541% | 0.26→0.32s (+23.1%) | 0.31→0.36s | 5→5 |
| 11 other `-C` | — | bit-identical | 0 | −3.4…+2.1% | — | — |
| all 13 `-C -F` | — | bit-identical | 0 | −6.3…+2.1% | — | — |

The 22 bit-identical configs put this batch's noise floor at ~±3.5%, so webND's +8.7% is real and
powergrid's +23.1% is real but +0.06s absolute. **Blast radius is structural, not lucky:**
`refineSweeps = (numInterior <= 1) ? 1 : maxSweeps` means a stack with at most one interior layer runs
exactly one sweep, so science2001/air30k/malaria cannot react; and `-F` never calls `refineHierarchy`
at all. Against OO the change is worth more than it looks: web-NotreDame's gap closes 5× (+0.121% →
**+0.025%**) and powergrid's win widens (−0.156% → **−0.210%**).

**Caps audited (instrumented counters) — three are dead code, one binds but must not be touched:**

| cap | value | max observed | binds? |
|---|--:|--:|---|
| `kCoreLoopLimit` | 10 | 10 (truncates) | **YES** — webND 923/430844 calls, `-F` 774/79003, air30k 11-17 |
| `kMinImprovement` | 1e-10 | — | **NO** — zero positive-gain rejections on any net |
| `coarsenModules(L, 1000)` | 1000 | **3** | no (333× headroom) |
| `round < 100` (×3) | 100 | **5** | no |
| `refineHierarchy` maxSweeps | 1000 | **7** | no |

`kCoreLoopLimit` fires often, so **#826 is wrong that it never does** — but raising it to 20 makes
webND **+0.048% worse** and the seed-123 malaria −0.314% "win" evaporated on seeds 234/345. It is a
trajectory perturbation, not a harmful truncation. Keep at 10. `kMinImprovement` is provably inert:
every rejected gated step had gain ≤ 0, never in (0, 1e-10]. `kFlatProbeMargin` 0.005 still separates
perfectly (winners ≤ 1.0000, losers ≥ 1.0079, essentially unmoved since F21) — keep.

**Combining absolute + relative (Daniel's suggestion) is algebraically degenerate.** Both conjuncts
test the same scalar, so OO's AND form ≡ threshold `max(A, R·startL)` and OR ≡ `min(A, R·startL)` — a
1-D dial, not a 2-D grid. Confirmed empirically: `A=1e-4, R=5e-3` is bit-identical to the default and
`A=3e-2, R=0` reproduces it too (3e-2 ≈ 5e-3 × startL). The same degeneracy holds in the OO form at
`InfomapBase.cpp:2332`. **A is only non-redundant when R=0** — which is its real job: an absolute floor
is what makes full convergence safe rather than a second dimension.

**And the shape question has a sharper answer than "no".** Geometric-decay stopping collapses: every
ratio from 0.1 to 0.9 gives the same 2-sweep answer, because sweep 2's gain is already <10% of sweep
1's — yet **41 sweeps still buys 0.093%**. The gain tail is made of individually tiny sweeps, so *no
gain-magnitude criterion can capture it*. The shape is fine; the framing "stop when gains get small"
is what cannot work. Only the threshold's position is a real lever. Per-layer knees were dominated
(one config reached full-convergence quality ~7% cheaper — inside noise, not worth the complexity).

**Run-results log added: `columnar_wip/columnar-search-runs.tsv`** (Daniel's request, for plotting the
codelength/time Pareto front). One row per measured run, 26 flat columns:
`batch, datetime_utc, load1m, reps, agg, binary_md5, commit, pr_issue, network, nodes, objective,
flags, engine, variant, knee_R, trials_N, seed, operator, operator_cfg, codelength, wall_s, cpu_s,
top, levels, derived, notes`. **Read `batch` before comparing times**: this session's noise floors
ranged ±3% to **13%** (the threshold batch measured 24.45/22.41/21.59s for a *bit-identical*
web-NotreDame partition), so the time axis is only comparable within a batch — hence the `load1m`,
`reps` and `agg` columns. `derived=1` marks rows reconstructed from reported percentages rather than
measured absolutes; exclude them for a clean front. `top`/`lvls` are populated only for the serial
batches. Batches so far: `perf-refresh-891` (13×5 at the merge tip), `knee-ab` (this change, serial),
`knee-budget` (the equal-CPU sweep above), `hsplit`, `freemove-verify`, `partseed-curve`,
`partseed-best` (see F24).

### F24 — Hierarchical search exploration round: seven candidates, two wins (2026-07-28)

Daniel: "go through the whole hierarchical algorithm and see if you can improve it and don't limit
yourself with current features or ideas." Seven candidates were implemented in isolated worktrees, all
env-gated with default-OFF verified bit-identical, and the promising ones adversarially verified.
**Everything below was measured at knee 5e-3 and must be re-baselined at the F23 default of 1e-3
before any of it ships** — webND now runs 5.5 refine sweeps instead of 2, which changes the ground
under at least two of these results.

**A correction to the record first.** The premise for revisiting the organic/bubble idea was that the
F8-F11 arc lacked seeded refinement. It did not: F7 implemented exactly the OO fine-tune init
(`LAB_SEED=2`, "seed pass-1 of optimizeTwoLevel = fine-tune, then aggregation = coarse-tune") and F10
added `LAB_ORGSEED` to A/B seeded vs from-singletons *inside* the bubble (seeded 5.651398/4.51s and
inert, from-singletons 5.589027/6.72s and climbing). The legitimate reason to revisit was different
and remains valid: the **engine underneath changed** — F11's air30k +14% was measured when aggregation
was base-only, the same defect whose fix (#835) moved regularized air30k 6.0118 → 5.5793.

#### THE UNIFYING MECHANISM (the most reusable output of the round)

**The pipeline's stages are not independent: pre-improving a stage's input disarms it.** F22 found this
from one side (refining an already-converged bottom is a full-price no-op). Four candidates rediscovered
it independently from other sides:

- **A (trajectory bottoms)**: a coarser bottom wins the post-build screen (powergrid by 4.7%) and then
  refines **0.24-0.54% worse** in 5/5 trials — the coarseness it gained is exactly the headroom
  refinement needed. Force-refining webND's coarse bottom: 1.05-1.66% worse in 5/5 at +45% CPU.
  **Corollary worth remembering: the post-build codelength is NOT a valid cross-granularity comparator**,
  so any future bottom candidate cannot be screened against another granularity this way.
- **D (mid-build seeded polish)**: the F10 fixpoint artefact does *not* reproduce — polish of a freshly
  nested layer is accepted 69/69 (webND), 71/76 (powergrid), so F7's freshness prediction was right.
  It still loses, because a gated improvement to an *intermediate* state is not monotone in the final
  one: placed before `refineHierarchy` it lowers the reference the from-singletons refine must beat,
  steals its accepts, trips the knee sooner, and corrupts the strategy screen (powergrid 5→7 levels,
  +0.61%). Placed after, it is monotone and never regressed but only mops up residue (+10-36% CPU for
  −0.004..−0.093%).
- **E (cross-parent relocation)**: accepts 19/26 passes at webND's leaf-module layer under `-F` but
  **0/24 at the same layer under `-C`** — `refineLayerWithinGrandparent` already reaches those
  configurations indirectly.
- **hsplit**: on base networks splits are accepted only *above* the leaf layer (science2001 13/13 at
  k=1, NotreDame 10/10 at k=2..4) while k=0 accepts **nothing** and is the most expensive level
  (NotreDame k=0 = 2.11s of a 3.12s operator budget, 0/19) — because refine(0) just re-derived it.

**Corollary: anything that helps `-C` marginally helps `-F` a lot**, because `-F` has no interior refine
to disarm. Three candidates independently landed there (E, D, B-insert), which makes narrowing `-F`'s
quality gap the most promising unshipped direction out of this round.

#### REJECTED, with the evidence

- **A — trajectory bottoms as extra screen candidates.** Zero codelength change on all 5 nets (and both
  `-C -F`) for +1.1..7.1% CPU. Winning granularity per net: webND fine blocks K~31.6k (trajectory 6.7%
  worse); powergrid trajectory K~615-637 wins the screen but refines worse; air30k/malaria the completed
  flat bottom dominates by construction (it *is* the coarsest trajectory level plus fine-tune plus
  merges: air30k flat build 5.394 vs best trajectory build 5.471). The ladder is squeezed out from both
  ends. **Do not retry "which granularity starts the build" — the lever is refinement headroom.**
- **B — interior level collapse / insert.** Neither changes best-of-10 codelength or level count on any
  net; collapse accepted 1× in 10 trials (a losing one), insert 4×, all losing. The real finding is the
  **rejection ladder**: removing the top level costs +0.35% (powergrid), then +1.9%, +7.2%, +23.8% going
  down, because a level's index-code saving scales with the units it groups. **The up-build's stopping
  rule is essentially exact, and refinement makes levels MORE worth keeping, never less.** Inserting a
  level below the leaf modules (the OO recursion direction) is catastrophic: +6.8% air30k, +9.7%
  science2001 — the columnar-6 vs OO-13 depth gap is not something the bottom of the stack wants.
  Pre-refine placement makes powergrid's insert fire repeatedly on the raw build yet land 4.749076 →
  4.749796 (+0.015%) worse: the inserted level steers refinement into a worse basin.
- **C — composition-change-gated seeded refinement (F7's unbuilt middle). This closes F7.** The
  composition-change distribution is **bimodal, not spread**: webND k=0 sweep 2 (mean frac 0.4573,
  reproducing F7's "~46% churn" exactly) has 2044/6050 grandparents *exactly* unchanged (33.5% of
  leaves), only 375 (6.2%) anywhere in (0, 0.4), and 3019 (49.9%) at ≥0.4. **There is no middle to
  tune — a finer dial cannot exist**, which is why the threshold curve is flat from X=0.02 to 0.4.
  Second finding: the gate can only fire on a *re*-refine, and `refineSweeps=1` for ≤1 interior layer
  means science2001/air30k/malaria never have one (history/total refine calls per `-N10`: webND 38/77,
  powergrid 30/60, the other three 0). Third and most useful: **seeding's quality damage is localised to
  the FIRST refine of each grandparent, not to staleness** — seeding every re-refine and sparing only
  the first costs +0.06..0.10% on webND against +0.91% for unconditional seeding. Speed was −1.6% inside
  a ±3% floor, i.e. nothing. NOTE: measured at knee 5e-3 where webND reaches 2 sweeps; at 1e-3 the
  re-refine domain roughly triples, so the *speed* half deserves one re-look.
- **D — mid-build seeded polish.** See mechanism above. Under `-C`: +10..41% CPU for zero change on 3/5
  nets, +0.033% on powergrid, only webND gains (−0.093%). Under `-F` the same knob is worth −0.11%
  (webND) and −0.23..−0.30% (powergrid) because it is then the only interior tuning there is.
- **E — cross-parent relocation.** Quality confirmed and seed-robust, cost claim refuted. Under `-C`
  the only win is powergrid 4.749076238 → 4.745919949 (−0.0665%, 0.28→0.28s CPU, 2 wins/2 ties over 4
  seeds); webND `-C` is bit-identical at N10 *and* costs a real +3.0% paired mean / +6.3% min-of-13 from
  24 full seeded move loops over a 38,941-unit layer that are all rejected. Under `-F` it is a genuine
  win: powergrid −0.0756/−0.1433/−0.1399/−0.1763% on **4/4 seeds** (0.16→0.19s), webND
  −0.035/−0.002/−0.052% on **3/3** (17.16→17.92s). Structurally unreachable on 3 of 5 benchmark nets
  (needs a ≥4-level stack; science2001/air30k/malaria make zero calls). Indicated fix: gate to layers
  above the leaf-module layer — the trace says k=1 accepts 0/24 under `-C` while k=2 accepts 6/22 and
  k=3 4/12, so that should delete the cost and keep the wins.

#### WIN 1 — the #890 split operator extended to the hierarchical path (Daniel's directive)

`splitLevelModules(k, L, allowSingletons)`: partition a level-(k+1) module's level-k children into
pieces, aggregate a piece-level network, run a **seeded move loop** over pieces (so a piece can land in
any module including an empty one → group-split *and* cross-parent relocation), gate on
`hierarchicalCodelengthFromStack()`. Called from the `coarsenModules` interleave for stacks with ≥3
levels, plus a once-per-run winner variant. `subClusterLeaves` generalised to `subClusterUnits` with the
enter-flow transform for interior levels.

`-C -N10` seed 123, CPU min-of-3 (load 24-57, indicative):

| network | off | auto+winner | Δ cl | Δ CPU | acc/att | lvls |
|---|---|---|--:|--:|---|---|
| **malaria** | 7.422254572 / 3.70s | **7.400465990 / 3.76s** | **−0.294%** | **+1.6%** | 9/21 | **2→3** |
| air30k | 5.393664418 / 4.52s | 5.391903126 / 5.72s | −0.0327% | **+27%** | 42/79 | 3→3 |
| air30k reg. | 5.576024192 / 4.09s | 5.575002740 / 5.13s | −0.0183% | **+25%** | 27/57 | 3→3 |
| web-NotreDame | 5.572794236 / 23.19s | 5.572610218 / 24.16s | −0.0033% | +4.2% | 10/70 | 6→6 |
| science2001 | 7.833436601 / 3.41s | 7.833339072 / 3.74s | −0.00125% | +9.7% | 13/38 | 3→3 |
| powergrid + 6 others | unchanged | unchanged | 0 | floor | 0 acc | — |

Malaria −0.294% for +1.6% is seed-consistent (−0.294/−0.274/−0.280% on 123/234/345) and is **the first
time a hierarchical `-C` solution beats malaria's repaired flat one**. No codelength regression
anywhere; determinism verified.

**The correction gate should NOT be inherited, but it is right per LEVEL.** `splitTopModules` returns 0
unless a module-move-capable correction is attached ("the base merge is a no-op"); that reasoning does
not transfer, because hierarchical over-merging comes from `buildHierarchyFromBottom`'s greedy
enter-flow super-search, which runs on base networks too — and indeed base nets do accept splits. But
only above the leaf layer. Hence the shipped policy `auto` = interior always + leaf only when a
module-move correction is attached, which recovers all of `all`'s codelength at 3-5× less operator cost.

**A load-bearing interaction:** with the per-trial split but *without* extending the winner deep-repair
hook to deep winners, malaria **regresses** 7.4223 → 7.4453 (+0.31%) — the improved hierarchical trial
outscores the unrepaired flat trials, the winner is no longer two-level-shaped, and the existing flat
repair never fires. The hook extension is not optional.

**Open cost problem:** air30k/reg buy −0.02..−0.03% for +25-27%, which fails the marginal-trade rule.
That cost is k=0 (~1.0s) plus the extra coarsening sweeps each accepted split re-triggers. Next step is
to ration k=0 the way F21/F22 ration the flat pipeline (cheap probe, or "only after the merge accepted
something"); malaria's win is also at k=0 but costs 0.06s against air30k's 1.0s, so the discriminator
is attempt volume, not level. Also flagged: `coarsenModules`' gated lambda copies all of
`m_hierLevels` **including the leaf network** on every step — pre-existing, but the split operator makes
it fire far more often, which revives the "B1 incremental gate" idea the TL;DR dismissed as "negligible
when gated" (it was measured when gated steps were rare).

#### WIN 2 — partial seeding: release the boundary, lock the cores (Daniel's idea)

Daniel: "maybe the seeding can be partial even to not lock too much." Built without touching
`seedAssignment`: compact the *locked* units' modules to 0..K-1 and hand each *released* unit a fresh id
K, K+1, … (compacting over locked units only is essential — compacting all modules first overflows the
sub-network id space at high release fractions). Endpoints verified: P=1 reproduces from-singletons
exactly, P=0 reproduces full seeding exactly.

Best setting = boundary release of the loosest half, leaf layer only (`bnd P=0.5 k0`):

| network | seeds | mean Δ cl | per-seed | Δ CPU |
|---|--:|--:|---|--:|
| malaria | 5 | **−0.211%** | +0.215, −0.243, 0, −0.613, −0.413 | **−11%** |
| powergrid | 3 | **−0.075%** | −0.126, −0.057, −0.043 (3/3) | 0% |
| web-NotreDame | 5 | **−0.063%** | −0.078, −0.011, −0.059, −0.082, −0.084 (5/5) | −2% |
| air30k | 3 | 0.000% | bit-identical every seed | 0% |
| science2001 | 3 | +0.016% | +0.009, +0.024, +0.015 (3/3 worse) | −4% |

**It costs no time** — a quality win at zero or negative CPU, which is rare in this arc, and it passes
the marginal-trade rule outright. Not a best-of-N lottery: the per-trial *mean* moves down at every seed
(webND −0.027..−0.072%, powergrid −0.083..−0.106%, malaria −0.164..−0.321%), i.e. the whole distribution
shifts.

**The inverse control is what makes this a mechanism rather than a coincidence.** Releasing the same
number of units by the *inverse* looseness ranking (lock the boundary, free the cores) gives a perfect
ordering 6/6 across networks and seeds, on both best-of-10 and trial mean:

**bnd0.50 < baseline < inv0.50 < rand0.50**

Inverse release is *worse than baseline*; boundary release is better. So which units you release matters
more than how many — it is a better-targeted search, not a differently-sized one. (`inv` beating `rand`
is a secondary hint that releasing a coherent stratum beats scattering holes through every module.)
`small` (release modules under a size threshold) is inert — T=2/3/5/10 all land at the fully-seeded
codelength. And **partial seeding is a quality lever, not a speed lever**: full seeding's −11..−22% CPU
lives at release ≤0.10 where webND is +0.47..+0.62% *worse*; wherever the codelength wins, CPU is inside
the noise band.

Caveats: air30k is inert *because* of the F22 skip (its `-C` winner is a flat-first trial whose leaf
layer is already skipped) — so F22 and partial seeding interact. science2001's +0.016% is below the
0.1% reporting bar but perfectly consistent 3/3. The optimum release fraction is not located (q=0.5 and
0.75 are near-tied, nothing finer tested), and the boundary metric (crossing link flow / total link
flow, computed inside the grandparent) was never compared against the `exit/(flow+exit)` alternative.

#### OPEN LEADS OUT OF THIS ROUND
1. Re-baseline everything at knee 1e-3 (F23) before combining anything.
2. Ration `splitLevelModules` at k=0 (probe or merge-triggered) to fix air30k's +25-27%.
3. Make `coarsenModules`' gate incremental (bit-exact) — cheapens every gated operator here.
4. Gate `refineLayerFreely` to layers above the leaf-module layer.
5. An `-F` quality package: E relocation + D mid-build polish + B interior insert all win there.
6. Partial seeding: finer q sweep, wider seed sweep, and compare the two boundary metrics.

### F25 — Partial seeding: release the boundary, lock the cores (PR #985, 2026-08-10)

**Daniel's idea, restated:** "there is not only a single way to implement seeded bubble ... maybe the
seeding can be partial even to not lock too much." That last clause is the whole result.

A grandparent re-refine had exactly two settings and both waste something. **From singletons**
(`refineLayerWithinGrandparent`'s default) rediscovers the entire sub-partition including the module
cores that were never in doubt, and it is the most expensive pass in the search. **Fully seeded**
(`seedAssignment`) reproduces the current partition, the gate reverts, and the pass is a full-price
no-op — F10's "fixpoint artefact", re-confirmed at F22 (seeding a converged bottom gains 0.0002%).
Partial seeding is the middle: rank a grandparent's units by how much of their flow leaves their
current module, LOCK the confident cores, RELEASE the loosest fraction q as fresh singletons.
Implementation compacts the LOCKED units' modules to 0..K-1 and gives released units fresh ids
K, K+1, … — compacting over all modules first can overflow the sub-network's id space at high q.

**The ranking is the mechanism, not the release count.** Inverse control (webND, q=0.5, s123):
`bnd −0.015% < base < inv +0.069% < rand +0.153%`; malaria trial mean `bnd −0.261 < iex −0.127 <
base < rand +0.050 < inv +0.081`. Releasing the same NUMBER of units by the inverse ranking is worse
than baseline. That is what distinguishes this from "a cheaper refine".

**Round 1 (at knee 5e-3) did NOT survive the deeper knee — and the fix came from a REJECTED idea.**
At 1e-3, round 1's setting (bnd q=0.5, leaf-only, always-on) gave webND only −0.024% (was −0.063%),
malaria's headline −0.211% turned out to have been carried by seeds outside 123/234/345 (seed 123
reproduces round 1 exactly at +0.215%, which validated the port), science2001 kept +0.016% on 3/3,
and extending to `-F` cost webND +0.080% on 3/3. What rescued it was F24-C's finding — the
composition-gated experiment that was itself rejected: **seeding's quality damage is localised to the
FIRST refine of a grandparent, not to staleness.** Turned into policy (partial-seed only when
`refineHierarchy` sweep > 0), every regression disappears. Worth recording as a pattern: a rejected
experiment's *diagnosis* outlived its *implementation*.

**Shipped policy:** bnd, q=0.40, re-refine only, all interior layers.

| config (`-C`) | before | after | s234 | s345 | s456 |
|---|--:|--:|--:|--:|--:|
| web-NotreDame | 5.567411908 | **5.560674868** (−0.121%) | −0.114% | −0.099% | −0.140% |
| powergrid | 4.746507150 | **4.739334923** (−0.151%) | −0.169% | −0.253% | −0.076% |
| netscicoauthor2010 | 4.051867517 | **4.049603407** (−0.056%) | −0.000% | −0.005% | — |
| other 10 configs | — | bit-identical | ✓ | ✓ | — |

**Milestone: web-NotreDame `-C` now BEATS OO** — 5.560674868 vs 5.566041380 (−0.096%). Its arc across
three PRs: +0.121% behind → +0.025% (F23 knee) → **−0.096% ahead**. It was the last large base network
where the columnar engine trailed. powergrid's win widened −0.16% → −0.21% → **−0.36%**. `-C` now
ties-or-beats OO on **9 of 13** configs.

**q sweep** (per-trial mean, always-on, s123; and RE+ALL best-of-10):

| q | 0.20 | 0.25 | 0.33 | 0.40 | 0.50 | 0.60 | 0.667 | 0.75 | 0.85 |
|---|--:|--:|--:|--:|--:|--:|--:|--:|--:|
| always webND | +0.170 | — | — | +0.005 | −0.028 | −0.036 | +0.013 | −0.011 | −0.012 |
| always powergrid | — | — | — | −0.164 | −0.159 | −0.070 | −0.085 | −0.070 | −0.004 |
| RE+ALL webND (best) | — | −0.094 | −0.113 | **−0.117** | −0.096 | −0.072 | — | −0.059 | — |
| RE+ALL powergrid (best) | — | −0.234 | −0.183 | **−0.191** | −0.128 | −0.142 | — | −0.073 | — |

Broad plateau, collapse below q≈0.33 when always-on, degradation above 0.6. Round 1's q=0.5 was
near-optimal but not optimal.

**Metric finding worth keeping: `exit/(flow+exit)` is DEGENERATE on undirected first-order networks.**
`FlowCalculator.cpp:1475` sets `node.exitFlow = node.flow`, so the ratio is 0.5 for every leaf and the
ranking collapses to node order. Proof: on powergrid that metric and its exact inverse (`iex`) give
**bit-identical** 4.736119954. It is a genuine metric only on directed/higher-order networks, so the
module-aware crossing-flow ratio ships. Head-to-head where `ex` is meaningful: webND bnd −0.024 / ex
−0.037 (tie under the RE policy); malaria bnd −0.009 / **ex +0.195**.

**Cost — one measurable bill.** powergrid −0.15…−0.25% for **+7.4% CPU** (2.97 → 3.19s at `-N100`,
resolving against a −0.3% floor; +9.7% on 0.31s at `-N10`). webND +1.2% against a ±2.1–2.4% floor =
not resolvable; netsci +0.0%. Pareto check: buying powergrid's quality with TRIALS instead costs the
baseline 2.97s (+860% CPU) to reach 4.737757 where this reaches 4.739335 at 0.34s — ~80× cheaper, so
the trade sits on the right side of the frontier. Per-trial overhead ≤1% (Infomap's own per-trial
timers summed over `-N10`, 6 reps: 22.635s base vs 22.820s against a 22.708s floor).

**Verified:** off switch (`COL_PARTSEED_Q=1`) → `.tree` byte-identical to baseline; determinism
byte-identical on re-run; `-2 -C` bit-identical on all 13; `-C -F` bit-identical on all 5 nets by
construction; full 13×5 refresh **62/65 codelengths bit-identical**, every OO and `-2` number
unchanged. Noise floors measured on known-bit-identical configs: ±2.1–2.4% webND `-N10`, −1.6%
science2001, −0.3% powergrid `-N100`, +16.7% politicalblogs (0.06s, timer-resolution bound, unusable).

**F22 interaction re-confirmed (item 5 of the brief):** air30k is bit-identical on every variant and
seed because its `-C` winner is a flat-first trial whose leaf layer is already skipped
(`m_bottomConverged`). Partial-seeding that converged flat bottom instead of skipping it was measured
and rejected: s234 −0.0329%, s345 −0.0113% for **+16%/+34%/+41% CPU** — worse than the fully-seeded
pass it would replace. On malaria the knob is inert for a different reason: its unchanged trials are
2-level stacks with no grandparent at all, which also explains why malaria's best-of-10 barely moves
while its trial mean drops 0.25%.

**Correction to F24.** The round-2 agent reported that F24's malaria −0.294% needed
`COL_HSPLIT_WINNER=all` rather than `auto`. That is wrong and F24 is correct as written: on the
round-1 binary `COL_HSPLIT=auto COL_HSPLIT_WINNER=1` reproduces **7.40046599** exactly, and
`COL_HSPLIT=auto` *without* the winner hook gives 7.445260297 — which is precisely the +0.31%
regression F24 already documents as the load-bearing winner-hook interaction. Re-verified directly.

### F26 — The knee revert: a measurement error, and what survives it (2026-08-11)

**F23's cost figure was wrong and the default has been reverted to 5e-3.** Daniel caught it by
arithmetic: web-NotreDame was 5.5728/21.4s at the #891 tip with OO at 171.6s; a later session had OO
at 158.3s, so the same code should land near 19.7s, against 24.8s measured — about +25%, far more
than the +8.7% F23 claimed for the knee.

Decomposed directly, interleaved, idle machine (load 3.3), web-NotreDame `-C -N10`, min-of-3:

| step | codelength | CPU | Δ cl | Δ CPU |
|---|--:|--:|--:|--:|
| knee 5e-3 (#891 tip) | 5.572794236 | 20.53s | — | — |
| knee 1e-3 (F23/#983) | 5.567411908 | 24.69s | −0.0966% | **+20.3%** |
| + partial seeding (F25) | 5.560674868 | 25.19s | −0.121% | **+2.0%** |

powergrid, min-of-4: 0.26s → 0.32s (knee, +23.1%, −0.054%) → 0.36s (partseed, +12.5%, −0.151%).

**Where F23's error came from.** Its A/B ran at load average ~20–25 with min-of-3. That inflated the
5e-3 arm's baseline (23.38s reported vs 20.53s idle) more than the 1e-3 arm (25.42s vs 24.69s),
compressing the delta from +20.3% to +8.7%. Min-of-3 under load was not enough separation, and the
two arms were not hit equally. **The lesson is not "measure more reps" — it is that an A/B under load
can be biased, not merely noisy, and the bias favoured the change.** The bit-identical-config control
used in F25 (ten configs the change cannot affect, whose walls must reproduce) would have caught it;
F23 had no such control because the knee touches everything it measures. Use a control arm that the
change provably cannot affect, or measure idle.

**What survives: the Pareto claim.** Re-tested at matched CPU on the idle machine — the old knee
genuinely cannot buy the deeper knee's quality with trials:

| config | codelength | CPU |
|---|--:|--:|
| 5e-3, `-N10` | 5.572794236 | 20.43s |
| 5e-3, `-N12` | 5.572723204 | 24.31s |
| 5e-3, `-N14` | 5.572723204 | 27.93s |
| **1e-3, `-N10`** | **5.567411908** | 24.35s |

At ~24.3s the old knee reaches 5.5727 where the new one reaches 5.5674, and `-N14` (+37% CPU) does
not move it at all — the trial distribution has saturated. So the deeper refinement is real, reachable
only by refining, and worth *offering*. It is not worth a fifth more CPU by default for a tenth of a
percent (Daniel's call), so it is a dial: `--tune-iteration-relative-threshold 1e-3` reproduces the
reverted default exactly (5.567411908) and `0` gives full convergence (5.566609295). The columnar path
honors an explicit value even when it equals the OO default, via the `parsedOptions` check from #825.

**Consequence for the OO comparison, stated plainly:** the "web-NotreDame beats OO" milestone was
mostly the knee's doing and is given back. At the shipped default webND is **+0.035%** vs OO (was
+0.121% before partial seeding, −0.096% with the deeper knee), and `-C` ties-or-beats OO on **8 of
13** rather than 9. Users who want the win ask for it with one flag.

**And partial seeding is BETTER at the restored knee** — the F25 cost question evaporates:

| network | at knee 1e-3 | at knee 5e-3 (shipped) |
|---|--:|--:|
| powergrid | −0.151% for **+7.4% CPU** | **−0.199% for +0.0%** |
| web-NotreDame | −0.121% for +1.2% (unresolvable) | −0.086% for +1.7% |
| netscicoauthor2010 | −0.056% for +0.0% | −0.056% for +0.0% |

powergrid gets a *larger* win at *no* cost, because a shallower refinement leaves more for a
well-targeted re-refine to find — the same mechanism as F22/F24 seen once more: **an operator's value
is a function of how converged its input is.** The full 13×5 refresh at the shipping configuration is
62/65 bit-identical to the pre-knee (#891) refresh, with only the three partial-seeding cells moving,
all improvements.

**Filed, not fixed:** `-hh` documents `--tune-iteration-relative-threshold` as "(Default: 1e-05)",
which is the OO default — the columnar default is 5e-3, so the help misleads `-C` users about what
they are changing from. Correcting it touches generated binding metadata (`make build-r-swig
build-python-swig build-binding-options build-js-metadata`), so it wants its own change.

### F27 — The split operator reaches the hierarchical path (PR, 2026-08-11)

Daniel: "the #890 split operator should be extended to the hierarchical path so you can use that in your
experiments." Shipped, but not in the shape the first round expected.

**The structural gap.** `moveLoop` always offers one empty module as a candidate
(`ColumnarMapEquation.cpp`, the `m_mMembers[cMod] > 1 && !m_emptyModules.empty()` branch), and
`seedAssignment` rebuilds that pool, so a *single* unit can always split off — including in seeded
loops. But a *group* never could: `mergeLeafModulesWithinParents` only coarsens, and
`refineLayerWithinGrandparent` re-derives a grandparent all-or-nothing, so one good split bundled with
several bad ones is rejected wholesale. `splitLevelModules(k, L, allowSingletons)` closes it — the
piece-level seeded move loop gives group-split AND cross-parent relocation in one operator.

**The finding that changed the design: the discriminator is TRIAL COMPETITIVENESS, not attempt volume.**
Round 1 (F24) reported the per-trial operator at malaria −0.294%/+1.6% but air30k +27% and reg +25% for
−0.02..−0.03%, and my diagnosis — "the discriminator is attempt volume, not level; malaria's win is at
k=0 too but costs 0.06s against air30k's 1.0s" — was **wrong**, refuted by per-trial codelengths:

| air30k trials | shape | off | on | Δ |
|---|---|--:|--:|--:|
| 1,3,5,7,9 | hierarchical | 5.4657–5.4732 | 5.4523–5.4563 | −0.20…−0.31% |
| 2,4,6,8,10 | flat-first | 5.3937–5.4033 | 5.3920–5.4025 | −0.006…−0.032% |

The operator accumulates **4.05%** of in-trial gain on air30k and delivers −0.033%, because ~85% lands
on hierarchical trials sitting 1.1–1.5% behind the flat-first trials, which can never win the
best-of-N. On malaria the same trials *do* win. Trial competitiveness is inherently cross-trial, so
**no within-trial rationing can separate the two networks** — level gating, piece-source gating,
per-level gain ratchets (malaria 0.114%/attempt vs air30k 0.068%, a 1.7× gap far too thin), attempt
caps (2.0 vs 3.7 per trial) and `m_bottomConverged` shape gating (separates air30k correctly and
malaria backwards) were each built, measured and dropped. Generalizable: **a repair operator that
raises mean trial quality can be worth nothing at best-of-N, and the cost/benefit split may live on an
axis no per-trial signal can see.**

**Shipped shape: drop the per-trial half, fix the once-per-run half.** Three components, each measured:
1. **Best-per-shape repair** — track the best *deep* trial separately and repair it when the overall
   winner is flat. Without it `COL_HSPLIT_WINNER` makes **0 attempts** on malaria (its winner is flat),
   which is precisely why round 1 believed the per-trial half was load-bearing.
2. **`winner` level policy** — leaf level only with a module-move correction, keeping the
   from-singletons piece source. webND operator 1.92s → 1.02s at identical codelength.
3. **Correction gate on the whole repair** — base networks otherwise buy −0.0005% (webND) / −0.0008%
   (science2001) for +7.0% / +0.3%, since the scaffolding (325k-node optimizer rebuild + 6-level seed +
   tree re-materialization) dwarfs the splits.

Plus one bit-exact fix: the gated lambdas in `coarsenModules` and `refineHierarchy` no longer snapshot
`m_hierLevels[0]` (~50 MB of leaf CSR per gated step on webND, twice per sweep). Two mechanisms were
built and removed rather than shipped: repair iteration (identical codelengths, 10–40% more attempts)
and a per-level productivity ratchet (inert — the existing dirty flag already prevents any level
reaching 3 attempts in one coarsening call).

**Results at the post-#985 baseline** (`-C -N10`, seeds 123/234/345, idle): malaria mean **−0.371%**
(−0.0688/−0.6134/−0.4305) at +5.1…11.1%; air30k −0.0085/−0.0007/−0.0021% at +1.9…2.9%; reg
−0.0020/−0.0223/−0.0305% at +1.5…3.1%; every base network bit-identical. Full 13×5: **59/65
bit-identical**, the six movers being those three networks under `-C` and `-C -F`.

**Why the win survived two intervening changes exactly** (the knee revert and partial seeding): malaria's
stack has a single interior layer, so `refineSweeps` is 1. The knee only bites with more than one
interior layer, and partial seeding only fires on a *re*-refine, which a single-sweep search never
reaches. Both commits are structurally inert on malaria, so neither the baseline nor the repaired value
could move — the numbers are digit-for-digit identical to the pre-rebase measurement, not merely close.

**Disjointness verified in both directions**, not assumed: with `COL_PARTSEED_Q=1` the split's three
networks are bit-identical (partial seeding is inert exactly where the split works), while partial
seeding stays live elsewhere (powergrid 4.749076 → 4.739600); and the split records **0 attempts** on
webND and science2001 against 11/5 on malaria.

**Merge conflict, resolved by composing rather than choosing.** Only `subClusterLeaves` genuinely
conflicted (`refineHierarchy` merged on offset): partial seeding had appended a seed pointer, the split
work had rewritten it as a wrapper over a new `subClusterUnits`. `subClusterUnits` took the seed
pointer as an extra parameter and `subClusterLeaves` became a one-line wrapper; all four call sites keep
their prior behaviour, confirmed by default-off being bit-identical on all seven networks.

**One structural note, documented rather than changed:** on a deep winner the hook constructs the repair
optimizer *before* the `hasModuleMoveCorrections()` bail, so base networks pay one
`setupColumnarOptimizer` they previously skipped (measured −0.4…0.0% on webND — net negative, because
the gated-lambda fix more than pays for it). Bailing earlier would mean duplicating the
correction-attachment predicate outside `addColumnarCorrections`, which would drift as corrections are
added; asking the constructed object is the robust form, and the cost is inside the noise floor.

**F27 addendum — the bundled snapshot fix, isolated (2026-08-13).** Daniel's point at the master
sync: F27 bundled the split operator with dropping `m_hierLevels[0]` from the gated lambdas'
snapshot, so its reported Δ CPU is a *net* of one change that adds cost and one that removes it —
exactly what the project protocol says not to report. Isolated by reverting only the snapshot
avoidance on the current tip (web-NotreDame `-C -N10`, min-of-3 interleaved, codelength bit-identical
throughout): the snapshot fix is worth **−2.8% peak RSS and +0.3% CPU**, i.e. no measurable CPU
effect at all.

So the F27 numbers stand as the split operator's own cost — the bundling did not flatter it. What the
original wording overstated is the *magnitude*: "~50 MB of leaf CSR per gated step, twice per sweep"
is true per step, but those snapshots are allocated and freed inside the step, so they barely touch
the run's **peak**. Peak is what `maximum resident set size` reports, and a transient allocation only
raises it if it coincides with the high-water mark. Corollary: the fix does **not** meaningfully
pre-claim the leaf-CSR single-owner work (#960), which is worth a further −30.5% RSS on top of it —
the two are near-independent, and an earlier claim that F27 had eaten part of #960's win was wrong.

### F28 — Merging master in: separating "the seeds moved" from "the search changed" (2026-08-13)

122 commits of master landed under the branch. The sync itself was mechanical — the same handful of
conflicts either way, all of them places where master had generalized something the branch had done
locally — but it invalidated every number in the performance section, and the interesting part is how
to show that none of the movement is the engine.

**Why a merge rather than a rebase, decided after trying the rebase.** Thirteen sub-PRs have been
rebase-merged into this branch, so each one's recorded merge commit *is* a branch commit. The rebase
detached **13 of 13** — the PRs would still render on GitHub (`refs/pull/N/head` is retained) but they
would be marked merged into a history that no longer contains them. Daniel's second point was the
better one: the perf section is a *latest snapshot* attached to whichever sub-PR is being reviewed,
not a cumulative log, so a linear history that silently re-parents every old measurement makes those
numbers read as current. A merge commit is an explicit baseline boundary instead. Cost: one
non-linear commit on a branch that will be squashed or rebase-merged into master anyway. Worth
knowing: the merged tree is **byte-identical** to the rebased tree (verified by diff, and the built
binaries share an md5), so nothing measured had to be redone.

**The one that matters is [#949](https://github.com/mapequation/infomap/pull/949), "seed every trial
the same way, in every mode."** The branch's serial path reseeded only in sharding mode
(`trialOffset > 0` or a `--trial-results` path given); master now reseeds unconditionally from
`m_baseSeed + trialOffset + trialIndex`. That is *the same formula the columnar branch already used
in its parallel path* — master generalized it rather than contradicting it, which is why the conflict
resolution was a deletion (drop the `isShardingMode()` guard) plus one surviving columnar line
(`m_columnarFlatFirstTrial`). Consequence: trials 1..9 of an `-N10` run draw a different sequence
than before, so every best-of-10 codelength is a new draw. On both engines.

The temptation is to eyeball the table and argue. The two controls settle it without argument:

1. **`-C -N1` is bit-identical pre-sync vs post-sync on 8/8 networks.** Trial 0 has
   `trialIndex == 0` and `trialOffset == 0`, so `trialSeed` reduces to the base seed either way —
   #949 cannot touch it. If the search had changed, this is where it would show, and it doesn't.
2. **Plain master's OO `-N10` equals the synced branch's OO `-N10` on 7/7 networks.** The branch is
   exactly neutral on the OO path, so every OO shift in the table came with master and not with us.
   This is worth keeping as a standing regression check, not just a one-off: it is cheap and it
   catches any accidental leak from the columnar work into the default engine.

With those two, the remaining per-cell differences are re-draws. The seed sweep confirms the
distribution didn't move: old→new `-C` over seeds 123/234/345/456 averages +0.039% (netsci),
−0.039% (malaria), +0.059% (powergrid) — all inside ±0.06%, with per-seed spread larger than the
mean shift, and signs going both ways within every network. Seed 123's two >0.1% cells (netsci
`-C` +0.122%, malaria `-C` −0.265%) are opposite tails of the same spread.

**On speed, `-N1` is the honest instrument** — it is the only place the two binaries compute the
same partition, so a time difference is code and nothing else. Min-of-5 to min-of-7, interleaved:
malaria −2.0%, air30k −2.6%, regularized ±0, powergrid one timer tick, science2001 +2.0%,
web-NotreDame **+4.7%** (+6.7% at `-N10`). Only web-NotreDame needed explaining, and my first
explanation was wrong: I attributed it to master's new flow post-conditions (#958/#961/#963) on the
strength of a `--no-infomap` delta of 0.99s → 1.03s. That reasoning was sloppy — 0.04s cannot account
for 0.13s, and I should have noticed the arithmetic didn't close.

**What it actually is: #948's cluster-data tree-shape validation, run once per trial by the columnar
engine.** Found by elimination and then confirmed, in this order:

1. Timing registry: `flow_calculation_s` 0.315 → 0.313 and `init_network_s` 0.153 → 0.142 are flat;
   the entire delta lives in `trial_optimize_s` (1.943 → 2.073). So it is not ingest or flow.
2. Post-conditions gated off in a measurement build: **0.003s, +0.1%** of the trial. Not them.
3. #954's iterator change reverted: regression unchanged. Not that either.
4. `sample` on both binaries: `InfomapBase::initTree` is **192 samples in the new binary and absent
   from the old one's top 25**. That is the answer, and it is where I should have started.

`initTree` builds two `std::map<Path, bool>` keyed by `std::vector<unsigned int>` — one entry per
path prefix per leaf — to reject cluster data giving a module both a leaf and a sub-module as
children (#898, shipped as #948). Correct for user `--cluster-data`. But `columnarPartition` calls
`initTree` every trial to materialize `opt.toNodePaths(...)`, which is Infomap's *own* output and
cannot mix depths by construction, so on 325 729 leaves it is ~1.6M map insertions per trial for a
check that can never fire. Gating it off: web-NotreDame `-C` +7.5% → **+2.0%**, `-C -F` +11.2% →
+4.2%; science2001 and air30k are inside noise, so the cost scales with leaf count × depth exactly as
the shape predicts.

**Say precisely what this is, because "a cluster-data fix slowed the columnar engine" sounds wrong.**
#948 changed five files and **none of them is `Columnar*`** — it did not touch the columnar core. It
made the *shared* `InfomapBase::initTree` more expensive, and `columnarPartition` is the one caller
that invokes `initTree` **per trial** (to materialize `toNodePaths` into the output tree). That call
is pre-existing on this branch — `InfomapBase.cpp:2023` on the pre-sync tip — so the sync did not add
a call, it made an existing one cost more. On ordinary input OO reaches `initTree` only once per run
(cluster data, best-result restore, deep repair; `initTrialPartition` is per trial but gated on
embedded JSON initial-partition paths), which is why OO gets *faster* across the sync while `-C` gets
slower. So the earlier framing — "a cost the sync imports and the OO path pays too" — was wrong on
both the mechanism and on who pays.

**And it is not the only thing #948 added.** Asked directly whether `initTree` was the whole story, I
went back and gated all three of its reachable additions independently rather than answering from the
one I had already measured. It is not:

| addition | `-C` | `-C -F` | `-2 -C` |
|---|--:|--:|--:|
| `initTree` mixed-depth shape check | +6.9% | +8.2% | +0.6% |
| `removeSubModules` loop condition (`numLevels()` → full child scan) | −0.7% | +0.4% | +1.2% |
| `aggregatePerLevelCodelength` per-child classification | +0.3% | +2.1% | +1.8% |
| all three | +8.0% | +8.8% | +2.5% |

The shape check owns the hierarchical searches. **`-2 -C` never reaches it** — `initTree` routes the
two-level case out to `initPartition` before the check — so its +2.5% is entirely the other two, and
a fix aimed only at the shape check would leave `-2 -C` exactly where it is. Worth remembering as a
shape: *a validation PR spreads across several call paths, and the one you measure first is not
necessarily the one a given search hits.* Earlier phrasings ("it is the whole measurable cost", then
"about three quarters") were both guesses at an aggregate I had not decomposed.

The design point behind it: a validation written for *user-supplied* input is being applied to
*engine-generated* input on the hot path. The fix is to let `initTree` know which it was handed. Left
as a follow-up rather than folded into a master sync, and **nothing is disabled on the branch** — the
gate existed only in a throwaway measurement build.

**Method note.** Three hypotheses died before the right one, and each was killed by a build rather
than an argument — gate the suspect off, rebuild, measure. That is cheap (≈40s a round) and it is
strictly better than reasoning about which upstream commit "looks like" it should cost something. The
profiler should have been step 1, not step 4: a 6% regression with bit-identical output is a
*localised* cost, and `sample` localises it in one run.

The other upstream change with teeth is `7da08cfb`, which hoists per-node-constant plogp out of the
**OO** move-loop delta. OO got 5–13% faster, so every columnar-vs-OO multiplier in the tables is
quoted against a better baseline than the previous refresh. The multipliers dropped; the columnar
times did not rise to meet them.

**Method note for the next refresh.** Absolute times are not comparable across sessions, and after
#949 neither are absolute codelengths across a seeding change. What survives both is: same-session
ratios, `-N1` for code speed, and the master-OO-equality check for neutrality. Recording the old
binary alongside the new one (build the pre-rebase tip into a worktree, keep both, interleave) is
what made all of the above cheap — worth doing by default before any master sync that crosses a
seeding or RNG change.

**F28 addendum — three wrong explanations, and what they have in common (2026-08-13).**

Daniel pushed back on three claims in the first draft of this entry. All three were wrong, and they
failed the same way, so the pattern is worth more than the individual corrections.

1. *"The web-NotreDame slowdown is master's new flow post-conditions."* It is not. Gated off in a
   measurement build they cost **0.003s, +0.1%**. The real cause is #948's cluster-data shape
   validation running per trial inside `initTree` (see above).
2. *"#960's CPU win shrank from −9.9% to −1.7% because the memcpys are a smaller share of a run that
   does more work per trial."* Nothing shrank. Rebuilt #960's **original** base (`9aa7fea9`) and
   original tip and measured them in the same session: **−3.6%**, and −3.6% against the current core
   too. The −9.9% was simply over-stated at the time. There was no change to explain.
3. *"The RSS difference is F27 pre-claiming part of #960's target."* Isolated by reverting only the
   snapshot avoidance: it is worth **−2.8% peak RSS and +0.3% CPU**. It cannot account for a ~5pp
   difference, and web-NotreDame's #960 RSS delta reads −24.7% / −27.1% / −30.5% across three
   sessions, so the "difference" was inside session spread all along.

**The common failure: I explained a difference before establishing that the difference was real.**
Each time, two numbers from two sessions disagreed, and each time I reached for a mechanism instead
of first re-measuring both arms in one session. The mechanisms were all plausible — that is what made
them dangerous, because a plausible story makes the number look explained and stops the enquiry.

The discipline that would have caught all three, in order:

- **Re-measure the original pair before theorising about why an effect changed.** Building an old
  base and an old tip costs ~40s each. It distinguishes "the effect moved" from "the number was
  wrong", and here it was the number every time.
- **Check the arithmetic closes.** 0.04s of `--no-infomap` delta cannot explain 0.13s. I had that
  number in front of me and did not subtract.
- **Profile before attributing.** A regression with bit-identical output is a *localised* cost;
  `sample` found `initTree` in one run, after three hypotheses had already died.
- **Kill hypotheses with builds, not arguments.** Gate the suspect off, rebuild, measure — cheap, and
  it produces a number instead of a story.

**F28 addendum 2 — the master sync turned on tests that had never run (2026-08-13).**

CI went red on `infomap_cpp_lifecycle_tests_columnar` after the merge, while a local
`make test-native OPENMP=0` was green. The cause is master's
[#947](https://github.com/mapequation/infomap/pull/947), *"compile the C++ test targets with the
OpenMP flags they branch on"*: before it, `_OPENMP` was undefined in the test translation unit, so
**every `#ifdef _OPENMP` test body compiled away to nothing.** The parallel-trials contracts live
inside those guards, and they are tagged `[columnar-contract]`, so they had been silently no-ops for
the columnar engine since the tag was added.

The bug they immediately found is **real, pre-existing, and not caused by the sync** — verified by
running the pre-merge and post-merge binaries side by side, which give identical numbers:

| `--columnar --entropy-corrected`, ninetriangles, seed 7 | pre-merge | post-merge |
|---|--:|--:|
| `-N4 --parallel-trials`, per-trial | 4.918622 ×4 | 4.918622 ×4 |
| `-N1` serial, seeds 7/8/9/10 | 3.635831 | 3.635831 |

OO is self-consistent on the same fixture (3.742114 for both paths), so this is the columnar engine's
parallel-trials path, not the harness. Note the serial columnar result *beats* OO — the search is
fine; it is the parallel worker path that loses something. A second, smaller failure in the same
suite is a sanity check tripping on round-off: `getIndexCodelength() >= 0.0` at `-5.9952e-15`.

Two lessons, and the first is the expensive one:

1. **A green test run proves nothing about code paths the build compiled out.** `OPENMP=0` is the
   *benchmark* configuration; using it as the *test* configuration silently skipped every parallel
   contract. Run both, and treat "this suite has `#ifdef` guards" as a reason to check what the build
   actually enabled.
2. **A test that has never failed is not evidence it has ever run.** These tests were tagged for the
   columnar engine, appeared in the ctest list, and reported as passing — three signals that all
   looked like coverage and were not.

### F29 — The leaf CSR existed four times over; now once (2026-07-29)

Prompted by a memory question, not a profile: *how much does a 1.5B-link network cost in the
columnar core vs OO?* Counting bytes off `sizeof` rather than guessing turned up an embarrassment.
Per stored link the columnar representation is exactly **24 B** (out target+flow, in target+flow,
`assign()`-sized, no slack) against OO's **48 B** (`InfoEdge` 32 + an out-vector slot + an in-vector
slot) — a clean 2×. Except a trial did not hold *one* leaf level. It held four:

1. `InfomapBase`'s native columnar leaf input (the staging arrays, kept across trials),
2. a local `Level leaf` that `setupColumnarOptimizer` copied them into,
3. `m_leaf0`, which `buildFromLevel` copied *that* into,
4. `m_hierLevels[0]`, a third copy pushed by every stack build — plus `m_lvl = m_leaf0` whenever the
   active level was the leaves (so `retuneLeavesWithinModules` made it four live at once), plus a
   further copy inside each `savedLevels` / `fineLevels` / `flatLevels` save-restore of the stack,
   and one more in `trajLevels[0]` on the trajectory-repair path.

So the representation was 2× leaner per link than OO and the implementation spent the win 4× over.
Nothing ever wrote into a level after it was built — verified: no `m_lvl.<field> =` or
`m_leaf0.<field> =` anywhere, aggregation always produces a *new* level — so every one of those
copies was of an immutable object.

**Fix: one owner, everyone else points at it.**
- `ColumnarLevel` moved to namespace scope (`ColumnarLevel.h`, aliased as `ColumnarTwoLevel::Level`,
  so no call site changed) so `InfomapBase` can hold one by value without including the core header.
- `buildFromBorrowedLevel` lets a trial read the caller-owned leaf level in place; the staging arrays
  became that single owner. Copies 1–3 collapse to one.
- `leaf0()` / `lvl()` are pointer accessors: the active level *aliases* the leaf network while the
  units are leaves and only owns storage for aggregated levels.
- `hierLevel(k)` routes level 0 of the stack to `leaf0()`, and slot 0 became an empty placeholder —
  which also makes every stack save/restore copy free of the leaf CSR. Same for `trajLevels`.
- `buildFromLevel` now takes its `Level` by value, so the four internal callers with dead locals
  (`superNet`, three `sub`) hand over storage by `std::move` instead of copying.

**Result — codelength bit-identical, memory down, and faster.** All **65** configs (13 networks ×
{`-C`, `-C -F`, `-2 -C`, OO, OO `-2`}) reproduce their codelength *and* their top-module/level counts
exactly. Peak RSS, same-session alternating runs, excluding the 8.5 MB process floor:

| variant | networks | median Δ peak RSS | range |
|---|--:|--:|--:|
| `-C` | 8 | **−33.7%** | −54.4% .. −18.4% |
| `-C -F` | 8 | **−28.6%** | −44.8% .. −22.0% |
| `-2 -C` | 8 | **−23.9%** | −43.0% .. −9.6% |
| OO | 7 | +2.3% | −1.9% .. +7.2% |
| OO `-2` | 7 | +2.2% | −1.4% .. +5.1% |

The OO rows are the control: that path is untouched, so its ±2% is the noise floor of the
instrument. Speed, interleaved min-of-4 CPU seconds (`-C -N10`): web-NotreDame **−9.9%**, malaria
−5.6%, powergrid −3.7%, science2001 −2.1%, air30k −0.5% — three leaf-CSR `memcpy`s per trial were
real work. Beware single wall-clock runs here: the same web-NotreDame `-C` config that measures
−12.9% wall interleaved showed **+49%** in one unpaired run.

> **Correction (2026-08-13, at the master sync).** The −9.9% above does not reproduce, and the fault is in
> that measurement rather than in anything the master sync changed. Re-run in one session, this PR against
> **its own original base `9aa7fea9`** gives **−3.6%** on web-NotreDame `-C -N10`; against the synced
> core it gives **−3.6%** as well, and a later multi-network batch put it at −2.1%. So the CPU effect
> is ~1–3.6% depending on session, identical on both bases. My first explanation for the discrepancy —
> that the memcpys are "a smaller share of a run that does more work per trial" — was wrong twice over:
> the run does not do more work (codelength and time are essentially unchanged), and the win did not
> shrink, so there was nothing to explain. **When a headline number fails to reproduce, re-measure the
> original pair before theorising about why the effect changed** — the cheap experiment (build the old
> base and the old tip, interleave) distinguishes "the effect moved" from "the number was wrong", and
> here it was the number.
>
> A second explanation was drafted for the peak-RSS side — that F27 had pre-claimed part of the win by
> dropping the `m_hierLevels[0]` snapshot from the gated lambdas — and it is wrong too. Isolated by
> reverting only that change: **−2.8% RSS, +0.3% CPU**; those snapshots are transient, so they barely
> touch peak. web-NotreDame's RSS delta for this PR reads −24.7% / −27.1% / −30.5% across three
> sessions, so the apparent movement was session spread. **Two mechanisms invented for one
> non-difference** — see the F28 addendum.

**F29 addendum — the merge onto the current core (2026-08-13).** Bringing this PR onto the synced
core surfaced a bug that no conflict marker pointed at, and it is the useful part of the story.
`subClusterUnits` and `refineLayerWithinGrandparent` both build a local `sub` level and hand it to
`buildFromLevel`. This PR changed that signature to take `Level` **by value** so the four callers
with dead locals could hand over storage by move. Independently, F25 added a
`buildPartialSeed(sub, ...)` call *after* that handover. Git merged the two cleanly — the lines do
not overlap — and produced a use-after-move that segfaulted reproducibly on exactly the two networks
where partial seeding is live (netsci and powergrid `-C`), and on no others.

Worth remembering as a shape, not just an incident: **a by-value signature change and a new read of
the same object are individually innocent and jointly fatal, and they are exactly the kind of pair a
three-way merge cannot see.** The fix is ordering — compute the partial seed before the handover, in
both call sites — and it is bit-identical, so the only cost of getting it wrong was the crash.

Two other things the newer core needed that this PR could not have known about: `splitLevelModules`
(F27) reads its level through `m_hierLevels[k]` at `k == 0`, which is now the empty placeholder slot,
so those reads had to move to `hierLevel()`/`leaf0()`/`lvl()` — 13 sites, and silent corruption
rather than a compile error if missed, since slot 0 is a valid empty `Level`. The lesson for anyone
syncing this branch again: after any conflict resolution, grep for direct `m_hierLevels[` **reads**
with a non-constant index and for `m_leaf0`/`m_lvl`, because the accessor indirection is exactly what
a merge will not reintroduce into code written after it.

And a process note on how it nearly went missing: this text was dropped once while re-splicing the
document, by a replace that ran from an anchor "to end of file" and swallowed the section after it.
Anchor edits to *both* ends of the range when the tail is not what you are replacing.

### F30 — Second master sync, done as a PR this time (2026-08-13)

One upstream commit, #991, which moves #948's cluster-data shape validation out of `initTree` to the
input boundary. Measured on the merged binary against the pre-sync branch, same session, min-of-3,
`-N10`, **codelength bit-identical on all 39 columnar configs**: web-NotreDame `-C` **−5.6%** and
`-C -F` **−7.2%** whole-run CPU, everything else at or inside noise. That matches the shape predicted
when the cost was first isolated — it scales with leaf count × depth — and it is smaller than the
`trial_optimize_s` figure (−6.3%/−6.5%) because the whole run includes ingest and flow, which the
change does not touch.

**Process change, and the reason for it.** The first sync (F28) was merged straight onto the branch
and pushed, and it pushed the branch **red**: three master gates this branch had never satisfied
(#947 OpenMP test flags, #927 config fingerprint, #941 R man pages) only surfaced afterwards. This one
went through a `sync-master-into-columnar` branch and a PR, so CI ran on the merged result *before* it
landed, and all three configurations were verified locally first. It also gives the sync a discoverable
snapshot of its own, which is what the perf-section convention is for — the previous sync's evidence
lives only in a commit message.

Worth keeping as the rule: **a master sync is a change to this branch like any other, so it gets a
branch, a PR, and a perf snapshot.** The cost is one extra PR; the thing it buys is not landing a red
branch.

### F31 — A parallel-trial worker is not a copy of the main instance (#989, 2026-08-13)

`--columnar --parallel-trials --entropy-corrected` returned the **one-level codelength on every
trial** — 4.918622 ×4 on ninetriangles seed 7, against 3.635831 from the same run done serially, with
all 27 nodes in a single module. The second symptom was a `checkRunSanity` trip on
`getIndexCodelength() >= 0` at −5.9952e-15: one module means an index codelength of zero up to
round-off.

**Cause.** `runTrialsInParallel` builds each worker as a fresh `InfomapBase` and hands it the run's
network as an *argument*: `worker.initNetwork(m_network)`. `InfomapBase::m_network` is a value member,
so the worker keeps its own default-constructed, **empty** one — the run's network is never stored
there. Anything the search reads back off `m_network` is therefore zero inside a worker.
`addColumnarCorrections` did exactly that for the entropy-bias divisor:

```cpp
double totalDegree = m_network.sumWeightedDegree();      // 0 in a worker
if (totalDegree < m_network.sumDegree()) …               // 0
opt.addCorrection(std::make_unique<BiasedEntropyCorrection>(mult, totalDegree));
```

and `BiasedEntropyCorrection`'s constructor guards `totalDegree > 0.0 ? totalDegree : 1.0`. So the
divisor was **1** instead of ninetriangles' 108 — the correction came out two orders of magnitude too
strong, every extra node in the tree was priced at ~0.5 bits, and the cheapest tree won: one module.
The guard is what turned a division by zero into a plausible-looking wrong answer; without it the run
would have produced `inf` and been noticed years earlier.

The object-oriented engine never had this because `initNetwork(Network& network)` pushes the same
figure into the objective from the **argument** — `m_optimizer->setNetworkProperties(network)`. The
columnar correction is built later and from the wrong source. Fix: derive the divisor in
`initNetwork(Network&)` alongside that call, from the network passed in, and have
`addColumnarCorrections` read the stored value. The rule for computing it now has one definition
(`BiasedMapEquation::entropyBiasTotalDegree`) instead of two copies that could drift.

**Why it had never been seen.** Not a regression: pre- and post-merge binaries agree. Master's #947
added the OpenMP compile flags to the C++ test targets; before it, `_OPENMP` was undefined in the test
translation unit and every `#ifdef _OPENMP` body — which is where the parallel-trials contracts live —
compiled to nothing. The cases were in the ctest list and reported as passing.

**Two things this says about the test suite, both worth more than the bug.**

*Worker-count invariance cannot catch a worker bug.* `Parallel trials with entropy correction are
invariant to worker count` is tagged `[columnar-contract]` and passed throughout, because both arms —
1 worker and 4 — run through `runTrialsInParallel`. A fact missing from every worker is missing from
both. Only a **parallel vs serial** comparison crosses the boundary where the fact goes missing.

*The parallel-vs-serial cases were asserting something false by construction.* They compared parallel
trial *i* against a serial `-N1` run with seed 7+*i*. A trial's result is a function of its seed **and
its global trial index** — `m_columnarFlatFirstTrial = (trialOffset + trialIndex) % 2 == 1` alternates
the hierarchy-build strategy — and a `-N1` run is always trial 0. Where the strategy changes the
answer the equality simply does not hold: on ninetriangles `--markov-time 1.5` the parallel vector is
[4.068, 3.771, 4.068, 3.771] while every `-N1` run returns 4.068. The existing cases passed on `-N1`
only because their own fixtures score the same either way — a green that was luck, and a red waiting
for the next change to the flat-first strategy. They now compare against a serial `--num-trials 4` run
element-wise, which is the invariant that is actually true: *`--parallel-trials` is a scheduling
choice and nothing else*.

**Coverage swept while here** (parallel `-N4` vs serial `-N4`, element-wise, `--columnar`): default,
`-2`, `-F`, `--entropy-corrected`, `--markov-time 1.5`, `--variable-markov-time`, `-d`,
`-d --recorded-teleportation`, `--preferred-number-of-modules`, states, multilayer, multilayer `-d`,
bipartite, weighted directed, `--meta-data` (first-order and states), `--cluster-data`,
`--no-infomap --cluster-data`. All agree. So the entropy divisor was the only run-scope fact the
columnar search was reading off `m_network`.

**Still open, deferred (#994).** The other half of the same asymmetry: workers never get the native
columnar leaf input either, because `buildColumnarLeafInput` runs in `RunSession` and the worker
bypasses it, so `m_columnarNativeInput` is false and every trial rebuilds from the InfoNode leaf tree
via `buildFromLeaves`. Measured at one worker (`OMP_NUM_THREADS=1`, min of 3, so parallelism is not a
factor), the worker path costs **+13.3%** (science2001 `-d`), **+20.2%** (web-NotreDame `-d`) and
**+7.5%** (air30k) CPU for the same four trials. Not attributed to one cause: workers also call the
full `initNetwork` per trial, regenerating the whole InfoNode leaf tree, where the serial path only
calls `removeModules()`. Isolating the two needs a build, which is why it is a separate issue and not
an extra paragraph here.

**The general lesson, which outlives this bug.** *A parallel-trial worker is not a copy of the main
instance.* It gets the config, the cancel flag, and one `initNetwork` call. Any run-scope fact the
search needs must arrive through one of those three, and the compiler will not tell you when one
doesn't — `m_network` is a perfectly valid empty object. Before adding a read of `m_network` (or of
anything else built in `RunSession`) to code the trial loop reaches, check what it returns in a
worker. Two more such reads exist today at `InfomapBase.cpp`'s `regularizedPriorOnly` lines
(`network().numLinks() == 0`, which is true in *any* worker, so `regularizedPriorOnly` degenerates to
`regularized` there). They only widen the gate on the one-level collapse rather than change what is
computed, and `-d --regularized` on the states fixture gives the same four trials in parallel as in
serial on both engines — but they are the same shape, and they sit on the shared OO path, not the
columnar one.

### F32 — Workers borrow the leaf SoA; the rest of the worker gap is not columnar's (#994, 2026-08-13)

The other half of F31's asymmetry. `buildColumnarLeafInput` runs in `RunSession`, on the main
instance only; `runTrialsInParallel` builds each worker and calls `worker.initNetwork(m_network)`
directly, bypassing that wrapper. So `m_columnarNativeInput` stayed false in every worker and
`setupColumnarOptimizer` took the `buildFromLeaves(m_leafNodes, …)` branch — rebuilding the columnar
structure from the InfoNode leaf tree on **every trial**, while the serial path borrows a leaf SoA
built once.

A worker cannot build its own: the CLI releases the links before the trials run
(`releaseInputLinksIfCli`), which is exactly why the main instance builds it early. So it borrows the
main instance's — sound for the same reason each trial's optimizer already borrows it (immutable for
the whole run, owner outlives every borrower), and it puts workers on the *same input construction*
as the serial path instead of a parallel one.

**The two constructions were numerically identical**, checked before and after on science2001,
powergrid, air30k and malaria: all four trials bit-identical, same top modules and levels. So this is
a pure cost removal plus the removal of a divergence class that was only ever a measured fact, never
a structural one.

**Effect.** One worker (`OMP_NUM_THREADS=1`, `-N4`, min-of-3, so parallelism is not a factor), every
(build, engine, mode) cell measured once per rep and cycled so drift hits all cells alike. Columnar
parallel-arm CPU, before the borrow → after:

| network | before | after | change | gap vs serial, before → after |
|---|--:|--:|--:|--:|
| web-NotreDame `-d` (325 729 leaves) | 10.23s | 9.68s | **−5.4%** | +17.6% → +15.2% |
| science2001 `-d` (7 170) | 1.61s | 1.55s | **−3.7%** | +12.9% → +6.8% |
| air30k (13 213 states) | 1.78s | 1.79s | +0.6% (not resolvable) | +3.6% → +7.4% |

The instrument's noise floor is set by the OO arms, whose code path this change does not touch at all:
byte-identical OO code measured 0.1–2.1% apart between the two builds, and its *gap* percentages —
differences of two noisy numbers — moved by up to 2 points (air30k OO +4.5% → +6.4%). So the two large
networks are real and **air30k is not resolvable**, which is the expected shape: the removed work is a
per-trial rebuild of the columnar structure from the leaf tree, so it scales with the network, and
air30k has 13k leaves against web-NotreDame's 326k. Do not read air30k's "+0.6%" or its gap moving the
wrong way as a regression; read it as below the floor.

**The residual gap is not columnar's, and the percentages say otherwise only because of arithmetic.**
Taken at face value the residual looks damning — on web-NotreDame the columnar worker path is +15.2%
against serial while OO's is +6.4%. But the worker overhead is an **absolute** per-trial cost, not a
proportional one, and in absolute terms **OO pays more**:

| network | OO extra, per trial | columnar extra, per trial |
|---|--:|--:|
| web-NotreDame `-d` | 0.58–0.91 s | 0.32–0.38 s |
| science2001 `-d` | 0.032–0.045 s | 0.024–0.046 s |
| air30k | 0.054–0.076 s | 0.016–0.031 s |

A columnar trial on web-NotreDame takes ~2.2s against OO's ~14s, so the same fixed overhead is ~6× the
fraction. That is the whole of the percentage difference, and the arithmetic closes. **This was very
nearly recorded backwards**: measured first with all three reps of one cell before moving to the next,
the OO arms came out 5–7% apart on byte-identical code, and on that data the residual read as
columnar-specific on web-NotreDame (+15.6% vs OO's +1.8%) and as engine-independent on the other two.
Ranked percentages of a fast operation are the wrong instrument; seconds per trial is the right one.

**What the residual actually is — not attributed to a number.** A profile diff of the parallel and
serial arms shows no single dominant cost: the parallel arm spends more in `sortChildrenOnFlow`,
`aggregatePerLevelCodelength`, the full `NodePaths` walk, malloc, and `generateSubNetwork`/`InfoNode`
construction, because the worker loop does per **every** trial what the serial path either does once
(`initNetwork`, against `removeModules()` between trials) or defers to the winning trial (sort,
per-level statistics, full tree collection). Each is under 1.5% of the run and the percentages come
from two different sample denominators, so no attribution is claimed. It is shared-path work — it
belongs on master by the rule that a fix outside `Columnar*` does — and it is filed as #996.

**A guard became load-bearing that was not before.** `setupColumnarOptimizer` gates the native path on
`m_columnarNativeInput && !haveHardPartition()` — hard cluster-data needs the InfoNode leaf tree for
`restoreHardPartition`. That second condition never mattered on the worker path, because a worker's
`m_columnarNativeInput` was unconditionally false; borrowing makes it true for the first time. Removing
the guard now **segfaults** rather than returning a wrong number, and the new `Parallel trials with
hard cluster-data match serial trials` case was verified to catch it. Worth generalising: *making a
disabled path reachable makes every guard on that path newly load-bearing* — enumerate them and test
each, rather than only testing the path you meant to enable.

**Not directly test-pinned, and why.** There is no assertion that a worker actually took the borrowed
path: `runTrialsInParallel` wraps each trial in `Log::ScopedMute`, so the detail line naming the input
path never reaches a `LogCapture`, and the only alternative would be an accessor that exists for the
test alone. The observable contract (parallel == serial) is tested and the cost is measured; a silent
regression here would cost speed, not correctness.

### F33 — #831 was never `restoreBestResult`'s fault, and its cost was never real (#998/#1000, 2026-08-14)

Two separate lessons, one from each half of the fix.

**The root cause was one level up from where the issue said it was.** #831 recorded the negative
`# codelength` as `restoreBestResult` re-`initTree`-ing without the `columnarL` override the other two
materialization sites apply, and the remedy as "fix the reentrancy, not by adding a third override".
That located the *carrier* and not the fault. The objective's network-level terms —
`MapEquation::nodeFlow_log_nodeFlow`, and each derived objective's equivalent — describe **whichever
network was active when they were last initialised**, which is root's children and only sometimes the
leaves. `initTree`'s multi-level branch calls `initNetwork()` *after* building the module tree
(`InfomapBase.cpp:1879`), so it leaves them describing the **modules**; `initSuperNetwork` does the
same by design. Nothing restored them, so `initPartition(vector<unsigned int>&)` scored the leaf
partition against a module network's terms.

The arithmetic is what identified it, and it closes exactly: the error is **one whole one-level
codelength**. politicalblogs' leaf term is −7.598 and two top modules give
`2·plogp(0.5) = −1.0`, so 6.739 − 7.598 = −0.859, which is the number in the file. On the twotriangles
fixture the same subtraction is 2.320730 − 1.556657 = 0.764074 against a one-level codelength of
2.556657. **A difference that equals a known quantity of the model is a much stronger signal than a
plausible mechanism** — it named the cause before any build was made.

Three consequences worth keeping:

1. **The bug was not columnar's.** The repro needs only the public API — `initPartition(<3-level
   tree>)` then `initPartition(<2-level clu>)` on one instance — and fails on plain master. The
   columnar engine merely *reached* it, by materializing through `initTree` every trial. So it landed
   on master (#998) and came back by sync (#1000), the rule now written at the top of CLAUDE.md.
2. **The seed-123 repro had gone stale, and that made it look fixed.** #987/#988's winner repair sets
   `bestTreeMaterialized`, which makes `restoreBestResult` early-return, so the corrupt path now runs
   only when the repair does *not* improve. At the default seed politicalblogs was clean; it was
   corrupt on 4 of 7 other seeds. A checklist repro that stops firing is not evidence of a fix.
3. **It was corrupting the benchmark set in plain sight.** science2001
   `--preferred-number-of-modules 25` wrote `-1.39324` (`-C`) and `-1.40803` (`-C -F`) at seed 123
   while the console read 8.23558553. Nobody had diffed the console against the file.

**The false positive: disjoint distributions that meant nothing.** The naive fix — re-init
unconditionally — measured a real +2.5% on web-NotreDame `-2 -C`, so it was guarded on a flag
recording which network the terms describe. In the sync sweep that same config then read **+3.4%**,
and a 5-rep confirmation gave ranges that did **not overlap** (18.67–19.07 pre-merge vs 19.51–20.00
merged). Every instinct said the guard was leaking, in exactly the config and roughly the size the
mechanism predicted.

It was noise. An instrumented build counted the guarded call site: **`reinit=0 skip=11` across
`-N10`** — the re-init never executes on that path at all, because a `-2 -C` trial always leaves the
terms describing the leaf network. A third arm with the member kept and the call deleted came in at
18.41s against the merged binary's 18.43s, and a re-run in a quieter window put pre-merge at 18.57s
against merged 18.43s, overlapping.

**Why it fooled the usual defences:** min-of-N and interleaved arms both assume the disturbance is
*symmetric* across the interleave. A neighbouring agent's build running for a few minutes is not — it
lands on whichever arm occupies that window, and min-of-5 preserves the damage instead of averaging it
out. **On a shared machine, non-overlap across arms measured minutes apart is still session structure.**
The instrument that settled it was not more timing but a counter: when a suspected cost has a specific
code path, count its executions first. Zero executions ends the question in one run; timing never does.

**Also learned, and now in CLAUDE.md:** `make build-native` does not track header dependencies (#999).
Since this fix adds a member to `InfomapBase.h`, the incremental build recompiled only
`InfomapBase.cpp` and left every other TU on the old object layout — a binary that printed correct
codelengths while writing `# codelength 2.62515e-313` to every tree file. It was caught only because
the binaries were md5'd against a clean rebuild. `make test-native` (CMake) tracks headers correctly,
so the C++ suites stayed green while the native binary was incoherent — the two disagreeing is the
worst version of this.

### F34 — L\* is not a cheaper L, and its search wins on its own objective (#1001, 2026-08-14)

Benchmarked `--non-redundant` (columnar L\*) against `-C` (base L) on the 8 L\*-eligible configs, both
arms interleaved in one session, min-of-3, and cross-scored each arm's partition under **both**
objectives with `-C --no-infomap -c <tree>`. Numbers in the PR's perf snapshot; three findings here.

**1. L\* ≤ L pointwise is false.** The intuition that removing redundancy can only lower the codelength
does not survive the enter codebook: for the *same* partition L\* is lower on ninetriangles (−9.1%),
netsci (−2.3%), powergrid (−3.8%) and web-NotreDame (−0.9%), and **higher** on jazz (+0.08%),
politicalblogs (+0.76%), science2001 (+2.3%) and pref-mods (+2.6%). The separate enter codebook is extra
module-codebook structure, and on partitions with many small modules it costs more than leave-one-out
saves. Consequence for the record: **no table may compare an L arm's codelength to an L\* arm's.** The
first draft of this comparison read "L\* is worse on science2001 (8.009 vs 7.833)", which is meaningless
— they are different objectives, and cross-scoring is the only way to ask a well-posed question.

**2. The L\*-aware structural search earns its place.** L\*(P<sub>L\*</sub>) < L\*(P<sub>L</sub>) on all 5
configs where the two arms find different partitions (netsci −1.73%, powergrid −1.11%, politicalblogs
−0.041%, science2001 −0.035%, jazz −0.0006%), and ties on the 3 where they coincide. It never loses. So
Phase 1's design — base-L leaf move loop, L\*-aware gating for every structural operator — beats
"search with L, rescore with L\*" without ever costing more than 1% wall. This is the measurement the
"why the leaf move loop is not L\*-aware" argument needed to stand on: the L\*-aware *structure* search
is the part that pays, and it is the part that is cheap.

**3. On the two largest-K configs L\*-gating changes nothing.** web-NotreDame `-d` and science2001
pref-mods produce the *identical* partition in both arms (same codelengths to all digits, same 5/6 and
25/2 shapes). Not a bug — the accept/revert decisions land the same way — but it bounds the claim: L\*
reshapes the map on mid-size networks (powergrid 5 top/5 levels → 3/7, politicalblogs 81 top → 2) and
is currently inert on the largest one in the set.

**Also found, both worth fixing in #1001:**

- **The memory/multilayer rejection does not fire on auto-detected input.** `Config.cpp:212` tests
  `config.stateInput || config.multilayerInput`, which only reflect explicit input-format flags —
  validation runs *before* the network is read, so a file whose content declares `*States` /
  `*Multilayer` sails through: `air30k.net --non-redundant` runs as `Type: higher-order state` and
  reports 5.547319829, malaria as `higher-order multilayer` and reports 7.522734393. Both are L\* plus
  the physical-codebook correction — the combination the PR says is rejected and never validated. The
  guard has to run after the network type is known (or read the sniffed type).
- **`--non-redundant-exact` is inert**, and verified so (byte-identical tree bodies). It is user-visible
  CLI surface, and it is in the config fingerprint, so today it produces two fingerprints for runs that
  are bit-identical.

**Not a #1001 finding, but surfaced by it:** the console `Levels` table prints **base-L** per-level bits
under `-C` (ninetriangles: table total 3.385831 against a reported L\* of 3.078067) — that much is the
PR's stated known follow-up. But on jazz the same table is **all zeros under plain `-C` too**, with no
L\* involved, so that one is a pre-existing columnar reporting gap and needs its own issue.

#### F34 addendum — the higher-order rejection was the wrong fix, and the tree round trip lied

Two corrections to F34, both worth keeping as they were made.

**1. "Fix the guard" had the sign backwards.** F34 filed the state/multilayer escape as a leak to be
plugged. That is wrong: **L\* only constrains impossible walks** — no immediate re-entry into the module
just left, no immediate exit from the one just entered — which is orthogonal to *which codebook* a step
is coded in. It therefore does not limit support for higher-order dynamics, and the physical/state
codebook correction should compose with it. The defect is that the rejection exists at all; and the
inconsistency F34 did spot (explicitly-flagged input refused, sniffed input accepted, same network) is
evidence *for* removing it rather than for tightening it. Measured on the four higher-order configs
(perf snapshot): L\* runs, costs nothing (−0.4% to −7%), and changes nothing — identical partitions on
multilayer-ex and air30k, ties within 2e-5 on malaria and regularized air30k with the sign going both
ways. So the relaxation is about correctness of scope, not quality. Metadata is still rejected and stays
a separate decision: the same walk argument applies, but L\* × `MetaCorrection` is unvalidated.

**Generalisable:** "the guard doesn't fire" is a report about mechanism. Whether the guard *should* fire
is a modelling question, and the objective's definition answers it — not the code. F34 jumped from the
first to the second.

**2. The physical `.tree` round trip is lossy for state networks, and cross-scoring through it produced a
number that looked like a finding.** Scoring air30k's partition with `-C --no-infomap -c <tree>` returned
L = 9.765607443 against a search-reported 5.392425413. The tempting reading — "the memory correction is
not applied on the `--no-infomap` path" — was wrong. Infomap had already said what happened: *"182
physical nodes have their states split across modules in this tree. A physical tree cannot express which
state belongs to which module … the partition read back is likely not the one that was written."* It
scored a **different partition**, faithfully. Through `_states.tree` every re-scored value reproduces the
search value to all printed digits.

This is the same trap as F33's, one layer out: a plausible mechanism (correction missing on the eval
path) was available for a number whose real cause was that the *input* was not what it claimed. The check
that settles it costs one run — re-score the partition the search itself reported and require the value to
come back **identical** before trusting any other cell of the table. Any cross-scoring 2×2 should have
that identity as its first assertion, on every network, not just the ones where it is convenient.

### F35 — L\* composes with every correction, and the guard that "protected" it was dead code (#1001, 2026-08-14)

Daniel's ruling (F34 addendum) generalises: L\* constrains which walk **steps** are possible, which is
orthogonal to *which codebook* a step is coded in, so **no objective and no input is out of scope**. The
four rejections `--non-redundant` carried — memory/multilayer input, meta data, `--entropy-corrected`,
`--lossy` — are removed rather than tightened, and all 13 benchmark configs now run under L\*.

**The memory/multilayer rejection could never fire from the CLI at all**, which the F34 addendum
under-stated (it said validation "only sees an explicit `--input-format`" — there is no such option).
`config.stateInput` / `config.multilayerInput` are set by `configureNetworkMode()` when the network is
*read*, which happens after config validation, and **no option sets them**. So air30k and malaria were
never actually blocked; the four higher-order rows in the perf snapshot are not new capability, they are
capability the guard only appeared to withhold. Meta data, `--entropy-corrected` and `--lossy` were
genuinely blocked. **Generalisable:** a guard on a field that is populated later in the pipeline is not
a weak guard, it is no guard — check *when* a field is set before trusting a validation that reads it.

**Why composition is exact, and how to test it.** A correction contributes an additive term through
`ColumnarTwoLevel::objectiveCorrection()`, which the L\* branch sums exactly as the base branch does. On
a **fixed partition** the term must therefore be identical under both bases — nothing in it may depend on
the codebook structure the base objective chose. That is a testable identity, not a hope:
`LstarMeta − Lstar == Lmeta − L` to 1e-9, both arms on the columnar engine, now a unit test. The lossy
objective shows the same thing across a parameter sweep: `--lambda` 1.5 → 5 moves the lossy term by 0.16
bits on `lossy_benchmark.net` while `L − L*` stays 0.057844703 to the printed digit.

**Two honest edges.**

- At the lossy default (`--lambda 1`) everything collapses into one noise module, where L\* equals L
  exactly (the single-module golden). Both jazz and the fixture give bit-identical values in all three
  arms — correct, but not evidence of anything. The λ sweep is the evidence; the collapsed case would
  have been a false positive for "lossy composes".
- `--entropy-corrected` composes *mechanically*, but its term is counted over module codebooks and L\*
  restructures those (a separate enter codebook per module, no index codebook). Spot check on jazz,
  identical partitions: L 6.881355491 vs L\* 6.886870402. Whether the bias *formula* transfers unchanged
  to L\*'s codebook structure is a modelling question left open, and worth flagging to whoever uses that
  combination first.

**No result moved.** All 38 recorded configs reproduce codelength, top-module count and level count
exactly after the removal, which is the expected outcome for deleting validation but is the kind of
"obviously safe" change that deserves the check anyway.

#### F35 addendum — the `--lossy` half is withdrawn, and the evidence offered for it was the defect (#1011, 2026-08-15)

**Withdrawn: that `--lossy` composes with L\*, and with it the heading's "every correction".** The
generalisation from F34 — L\* constrains which walk *steps* are possible, which is orthogonal to which
codebook a step is coded in — still holds for a correction that **adds** a term. `LossyCorrection` does
not add one: its noise credit hands the module's naming cost back at coefficient exactly **+1**, which is
what `scoreStackBase` charges and *not* what `scoreStackNonRedundant` charges (`nrLeafCodebookRate >= 1`).
So `--non-redundant --lossy` reported a J that was too high on every credited module and gated on the
wrong comparison. The derivation, the magnitudes and the reason the fix is not a one-liner are in **F40**;
the rejection F35 removed is reinstated in `applyAndValidateLossyInteraction` by the PR that files #1011,
this time for the reason that was missing the first time. F35's other conclusions stand: the
memory/multilayer guard really was dead code, the four higher-order rows really were capability the guard
only appeared to withhold, and `LstarMeta − Lstar == Lmeta − L` really is the right identity for
`MetaCorrection`. Only the lossy claim is retracted; `--entropy-corrected` remains the open edge F35
already flagged.

**The λ sweep was the tell, not the evidence.** F35 offered "`--lambda` 1.5 → 5 moves the lossy term by
0.16 bits while `L − L*` stays 0.057844703 to the printed digit" as proof of composition. Re-measured on
the pre-fix binary (`md5 32d7f08ccd5dbfeab91439f3bb568f2c`), fixed partition on `lossy_benchmark.net` with
`lossy_benchmark.clu` and `--no-infomap`:

| λ | `-C --lossy` | `--non-redundant --lossy` | `L − L*` |
| --- | --- | --- | --- |
| 1 | 2.4099867595799425 | 2.3521420558461954 | 0.05784470373374706 |
| 1.5 | 2.653992887305974 | 2.596148183572227 | 0.05784470373374706 |
| 2 | 2.7309159642290513 | 2.673071260495304 | 0.05784470373374706 |
| 2.5 | 2.807839041152128 | 2.749994337418381 | 0.05784470373374706 |
| 3, 4, 5 (gate shut) | 2.818018368324836 | 2.760173664591089 | 0.05784470373374706 |
| no `--lossy` at all | 2.818018368324836 | 2.760173664591089 | 0.05784470373374706 |

The constancy is not "to the printed digit" — it is **bit-identical at every λ, and identical to the
difference with no lossy term at all**, while the three modules' rates are 1.0021645 / 1.0075758 /
1.0111111. A credit that was actually derived against L\* would have to move when the codebook rates it is
charged against are not 1. Sameness was read as "the correction is objective-independent, therefore it
composes"; it is the signature of a hardcoded coefficient 1, i.e. of a correction that was never derived
against the second objective at all.

**Generalisable, and it is F37's distinction one step earlier.** The additive-composition test — fix the
partition, require the correction term to be identical under both bases — is the correct test for a
correction that *adds*. For one that *substitutes* part of the base objective's own accounting, the same
observation flips sign: an identical correction term under both bases is not the pass condition, it is the
failure signature — a substituting term is supposed to track the rate the base objective charged the
quantity it replaces, and under L\* that rate is not 1. F35 ran one test against two kinds of correction
without noticing there were two
kinds; F37 named the distinction, and F40 supplies the missing derivation for the lossy case. When a check
returns *exactly* the same number under a change that should have perturbed it, ask what would have had to
be true for it to move before recording it as agreement.

### F36 — Splitting a 4284-line file is a measurement problem, not a text problem (#1003, 2026-08-14)

`ColumnarMapEquation.cpp` held four unrelated concerns; the split is mechanical. What made it a *change*
rather than a move is that this build has **no LTO** (`-O3` only), so the translation-unit boundaries are
optimizer boundaries. Two consequences that decided the layout:

- The per-candidate arithmetic (the move deltas, and the hoisted forms that exist specifically to shave
  6 of 13 `plogp` calls off the inner loop) went into a **header**, `ColumnarObjective.h`, so it still
  inlines into `moveLoop`. `removeModuleTerms`/`addModuleTerms` stayed in `moveLoop`'s own TU for the
  same reason. Had they gone into a sibling `.cpp` the code would look better organised and run slower,
  with nothing in the diff to say so.
- `MapEquation.h` already declares an `OldSideTerms` at **namespace scope** (deliberately, so the
  privately-inheriting OO objectives can pass it by `auto`). The columnar kernels have the same names, and
  they only coexisted because they sat in an anonymous namespace inside one `.cpp`. Promoting them to a
  header at `namespace infomap` scope would have broken any TU that sees both. They live in
  `namespace infomap::columnar`, opened with one `using namespace columnar;` per consumer, so no call
  site changed.

**The seam is where the objective becomes nameable.** `hierarchicalCodelengthFromStack` had grown to 53
lines of base-L plus 63 of L\* behind an `if`, sharing only a teleport preamble and two accessor lambdas.
It is now `StackTerms` (what a stack scoring reads, resolved once) plus `scoreStackBase` and
`scoreStackNonRedundant`, bodies verbatim. The struct is the content: it states what a base objective's
scoring depends on, so a scorer is a function of the partition rather than of the whole optimizer. This is
also the shape a third objective would plug into — but deliberately **not** an abstraction (no template
policy, no virtual objective, no subclass). L\* differs from base L only in the cold path, so any of those
would be machinery for a hot-path variant that does not exist, and the one attempt at that variant was
measured and reverted in #1001. Daniel's instruction was explicit that an experimental modularity
objective must not drive this design.

**Two things the `if` was hiding.** It shadowed the function-scope `double total` with its own, which
`-Wshadow` (on in this build) had been reporting at `ColumnarMapEquation.cpp:1767` all along. And both
branches allocate three `std::vector`s per level per call — pre-existing, shared, and now visible as
shared rather than looking like something L\* introduced. Left alone on purpose: it is the kind of fix
that does not belong inside a move.

**Verification that a move deserves.** 38 of 38 recorded configs reproduce codelength, top-module count
and level count exactly; min-of-3 interleaved A/B on the two binaries (identical partitions, so time is
code) gives −0.64% to +0.85%; 31/31 tests in all three build configurations. An earlier A/B put powergrid
at +1.92% at min-of-3, which at min-of-9 was +0.52% against a baseline spread of 0.257–0.348s — the same
lesson as F28: **a threshold crossing on a 0.25s config is a statement about the session, not the code.**

### F37 — A correction that *substitutes* inherits the objective's coefficient; only an *additive* one composes freely (#1009, 2026-08-15)

`-C --non-redundant` on state / memory / multilayer input reported L\* too high. The size of the error
was a clean function of the partition: two triangles with all six nodes duplicated into two
indistinguishable states, partition unchanged, gave exactly **+1/56 bits**; duplicating only node 3 gave
exactly **+3/784**; ninetriangles all-×2 gave **+0.073076923077**; `examples/notebooks/data/jazz.net`
with a subset of its nodes lifted to two states each gave **+0.0045** (30 split nodes) and **+0.0189**
(78). Always positive, always growing with the number of
physical nodes holding several states in one module. `L` was invariant to `1e-15` throughout, so the
duplication was correct and the defect was in the objective.

**The mechanism.** Both stack scorers read a level-1 module's leaf flows only through
`F_m = sum_{leaf in m} plogp(flow)`, linearly. `MemCorrection` is not a term added beside them — it is
the same objective with `F_m^state` replaced by `F_m^phys`, i.e. a **substitution**, and a substitution
is charged at whatever rate the surrounding term consumes `F_m`. The two objectives do not agree:

- `scoreStackBase`'s level-1 block collapses algebraically to `plogp(T) - plogp(qExit) - F_m` with
  `T = moduleFlow + qExit`. Coefficient of `F_m`: exactly **1**.
- `nrEnterWithin` charges `-qEnter*F/moduleFlow` from its enter half and `-(usage/T)*F` from its within
  half. Coefficient: `qEnter/flow + (flow + qExit - qEnter)/(flow + qExit)`, which is
  `1 + qEnter*qExit/(flow*(flow+qExit))` — **>= 1**, equal to 1 only when `qEnter == 0` or `qExit == 0`.

`F^state - F^phys <= 0` (plogp is superadditive under splitting), so charging it at 1 instead of at
`rate >= 1` under-subtracts, and L\* came out high by `(rate - 1) * (F^phys - F^state)`. The sign of the
observed error was the confirmation before a line was written.

**The rule this generalizes to** — and the reason it shipped. `src/io/Config.cpp` justified composing
every correction with L\* on the grounds that "they are additive terms that `objectiveCorrection()` sums
on top of whichever base objective is selected". True, and true of the *value* for Meta / Bias /
Preferred, whose terms carry their own objective-independent rate: metadata is charged per unit of
node-visit flow, and L\* changes which codebook names a node, not how often a node is visited. False for
Mem, which re-encodes a codebook the base objective already priced. **Additive terms compose; substitutions
inherit.** `MemCorrection` is the only one of the five that substitutes — `LossyCorrection` is the near
miss, see below.

**The fix, and why the teleport preamble had to move.** `ColumnarTwoLevel::leafCodebookRates()` returns
the active objective's per-module rate (empty under the base objective, so its arithmetic is untouched
down to the summation order), and `MemCorrection` returns `sum_m rate_m * (F_m^state - F_m^phys)`. The
rates must be the *same* enter/exit the scorer used, teleport augmentation included — re-deriving them
from the link-only crossing flows would be wrong on exactly the flow models (`--regularized`,
`--recorded-teleportation`) where nothing else would flag it. So the preamble is now
`buildStackTerms()`, consumed by both `hierarchicalCodelengthFromStack()` and `leafCodebookRates()`,
rather than duplicated. `StackTerms` moved out of the anonymous namespace into `infomap::columnar` for
that (the header only forward-declares it).

**Verification.** Every duplicated case now equals its physical L\* to `<= 9e-14`; 12 `-C` configs are
bit-identical (`delta == 0.0`) against the pre-fix binary; jazz `-C --two-level -N20` 6.861229774903977
and `-C --non-redundant --two-level -N20` 6.817184613565288 both unmoved; 31/31 tests in all three build
configurations. The regression test builds the physical and duplicated networks from the same edge list
in-process, undirected / `--directed` / `--flow-model rawdir`, two-module and multi-module — it fails on
all six L\* assertions without the fix.

**Deliberately not fixed, recorded here.** (1) The leaf **move loop** stays base-flavoured under L\*
(`--non-redundant-exact` documents this: L\* drives the structural search, the base objective drives the
move arithmetic), so `MemCorrection::initMoveLoop`/`moveDelta`/`applyMove`/`mergeDelta` keep coefficient
1 by design. (2) `LossyCorrection` has the same defect **in kind** — it re-adds `sum plogp(f_i)` at +1 to
cancel what the base charged at −1, and L\* charges it at `-rate` — but it is not a mechanical
re-weighting (`l_m` is normalized by `F_m`, not by `T`), it is feature-gated behind
`INFOMAP_FEATURE_LOSSY_MAP_EQUATION`, and combining a rate-distortion penalty with L\* is a modelling
question that needs its own derivation — filed as #1011. (3) `MetaCorrection` was checked and is **correct** at
coefficient 1 — see the rule above; the test that asserts it stays green and its comment now says which
class of correction it speaks for.

### F38 — The engine that computes the total must also compute the decomposition (#1002/#1013, 2026-08-15)

Four separate user-visible defects, one cause. The columnar core computes its codelength **on the
stack**; every consumer that reads the materialized `InfoNode` tree was therefore reading a different
objective, or nothing at all.

- **Nothing at all.** `InfoNode::codelength` is written by exactly one function,
  `calcCodelengthOnTree`. `initTree`'s `maxDepth == 2 || twoLevel` shortcut never calls it, and a flat
  `.clu` reaches `initPartition` without going through `initTree` at all. So jazz `-C` printed a
  per-level table of `0.000000` next to `Best codelength 6.862755928`, and politicalblogs `-C -d -N2`
  printed `0.000156` — verbatim the *previous* trial's root value for a 2-module top level, on a
  79-module one. A leaked stale number is the proof that the field was never written rather than
  computed as zero.
- **A different objective.** netsci `-C --non-redundant -N10`: table Total `4.103756` against
  `Best codelength 3.892209764`. The table was summing L on a run whose headline is L\*.
- **A different objective, in the codelength itself.** `evaluateColumnarPartition` falls back to
  `calcCodelengthOnTree` for a ragged tree, and there is **no object-oriented L\*** —
  `grep -rn "nrEnterWithin\|nrExitTerm" src/ | grep -v Columnar` is empty. So
  `-C --no-infomap -c <ragged.tree> --non-redundant` returned *exactly* the value without the flag:
  ninetriangles 3.458078031 both ways, against a true L\* of 3.237864808 (+6.8%).
- **A missing objective.** The same fallback silently dropped `--preferred-number-of-modules`, the one
  correction with no object-oriented counterpart. Not a rounding error: the whole 4-bit penalty, gone.

**What made the ragged case fixable at all.** L\* is *exactly* invariant under inserting a pass-through
(single-child) level and the base map equation is not. The parent's enter codebook is
`e*(plogp(e) - plogp(e))/e == 0` and the child's leave-one-out exit term has numerator
`plogp(x) - 0 - plogp(x) == 0`; under the base objective the same node costs
`plogp(x+e) - plogp(e) - plogp(x) > 0`. Measured on ninetriangles with one such level above every leaf
module: base 3.38583082 → 3.97958082, L\* 3.078067323 → bit-identical. So a ragged tree can be made
rectangular *for free* under L\*, and only under L\* — which is what gates the padding on
`nonRedundant`, and why the guard inside `seedHierarchyFromLeafPaths` stays strict: it is what keeps
the base scorer honest.

**The one exception, and the shape of its fix.** `--entropy-corrected` counts NODES
(`m_multiplier * sum_k hierLevelSize(k) / (2*totalDegree)`), so the phantom levels inflate it. The
implementation does **not** subtract an analytic `padNodes*multiplier/(2*totalDegree)` term: it marks
the phantom stack nodes while walking the leaf chains and takes *their breakdown entries* off the total.
Same number (ninetriangles ragged: 3.468634039 = 3.237864808 + 36/156, one pad node short of the padded
tree's 3.475044295 = +37/156), but derived rather than asserted — and it stays right if a future
correction also charges per node. This is only possible **because** the breakdown exists: an analytic
discount would have to name `BiasedEntropyCorrection` in `InfomapBase`.

**A fifth defect the same instrument exposed.** The one-level fallback priced its collapse with
`getOneLevelCodelength()` — `calcCodelength` on a tree with **zero** modules — while the collapse
installs **one**. Under `--entropy-corrected` those differ by exactly `multiplier/(2*totalDegree)`
(ninetriangles 4.918622452 vs 4.925032709; er(80, 0.2) 6.315339939 vs 6.315739939), and the fallback
demonstrably fires there. Identical for the base map equation with no corrections, which is why it had
survived. The object-oriented path shares the convention at the analogous site — **not** changed here;
that is a master question, filed as a follow-up.

**The lesson, stated as a rule.** *A reported decomposition is a claim about the same objective as the
reported total; if the two come from different code, they will disagree, and only one of them is being
tested.* The per-level table had no test asserting it sums to `codelength()` — that one assertion,
added in `test_map_equation_invariants.cpp`, fails on **eleven** of the twelve engine × objective ×
depth combinations before this change and is what turned four scattered symptoms into one fix. It also
immediately caught a **sixth**, out of scope here: with `--num-trials > 1` and a best trial that is not
the last, `restoreBestResult` re-materializes the winner through `initTree` and the flat shortcut leaves
it unscored again — for *both* engines (object-oriented `--two-level -N3` on ninetriangles sums 0.936
against a codelength of 3.518; `-C -N10 -o json` on jazz writes `sum(modules[].codelength) = 0.531`
against 6.863). The console table escapes because it is captured as a string from the live tree of the
winning trial; only the rewritten **file** is wrong.

**Two adversarial corrections worth keeping.** (1) "`--non-redundant` is the only configuration where
the object-oriented fallback is wrong" was false — `--preferred-number-of-modules` is worse, and its
error (4 bits) is 18× the L\* one (0.22 bits). The right statement is: *the fallback reproduces exactly
those corrections that have an object-oriented counterpart in `calcCodelength`.* Verified pairwise on a
rectangular tree for base, `-d`, `-d --recorded-teleportation`, `--markov-time`,
`--variable-markov-time`, `--entropy-corrected`, `--meta-data` and `--regularized` — all agree;
`--preferred-number-of-modules` is the only one that differs (7.38583082 vs 3.38583082). (2) The
one-level fallback was diagnosed as "exact, no numeric change required" on the strength of the
`L*(one module) == L(one module)` identity, which is real but is **not** the identity that site needs:
the comparison is zero-module against one-module, not L against L\*.

**Left alone on purpose.** `getIndexCodelength()` is made objective-correct **only** under
`--non-redundant` (where `m_optimizer` holds a base index term and `getModuleCodelength()` was
returning `L* - L_index`, a hybrid). Under `--entropy-corrected` the columnar root charge and
`m_optimizer`'s index term differ by `multiplier/(2*totalDegree)` — but so do the **object-oriented
engine's own two answers**, since its per-level table charges the root `calcCodelength(m_root)` while
`getIndexCodelength()` returns the objective's bookkeeping (twotriangles `--entropy-corrected`: 0.214286
vs 0.178571). Picking one here would only make the engines disagree, so it is a master decision, and
the differential test that caught it stays as it was.

#### F38 addendum — what the review round measured (2026-08-15)

Four corrections to F38, one of them to a number in F38 itself. Each was reproduced before it was
fixed and re-measured after; the binaries are `07e63a8afc5d7d1191d1e8d911e300d9` (pre-change tip,
rebuilt from `0ef580e3` and reproducing that digest exactly) and `73d33a045d0cb930dca7c1174d98e583`.

**1. The assertion count above is wrong: 7 of 12, not eleven of twelve.** F38 says the new per-level
assertion "fails on **eleven** of the twelve engine × objective × depth combinations". Re-measured by
copying this PR's `test/cpp/test_map_equation_invariants.cpp` onto a clean `d88f1c77` worktree and
running that case alone: `assertions: 24 | 11 passed | 13 failed`, and the 13 failures fall on **7**
of the 12 combinations —

| combination | failing assertions | before |
|---|--:|---|
| ninetriangles `-C --two-level` | 2 | table 0, reported 3.51775 |
| ninetriangles `--non-redundant` | 1 | table 3.38583 (base L), reported 3.07807 |
| ninetriangles `--non-redundant --two-level` | 2 | table 0, reported 3.34451 |
| states.net `-C` | 2 | table 0, reported 2.01141 |
| states.net `-C --two-level` | 2 | table 0, reported 2.01141 |
| states.net `--non-redundant` | 2 | table 0, reported 1.92886 |
| states.net `--non-redundant --two-level` | 2 | table 0, reported 1.92886 |

Eleven is the count of *passing* assertions, transposed. The reviewer who caught it wrote "6 of 12"
and then listed seven, so both figures in circulation were wrong; the measurement above is the one to
keep. `--non-redundant` on ninetriangles is the only combination that fails just one of its two
checks — its table is non-zero and on the wrong objective, so it fails the equality and passes
`sum > 0`. That distinction is the whole point of having both checks.

**2. The empty-path bail was live code, and its comment was false.** F38's fix rectangularizes a
ragged tree by repeating each short path's finest module id, and bails when a path is *empty* — with
a comment claiming `initTree` "normalizes a bare top-level leaf into a module of its own". It does —
but only inside its `maxDepth == 2 || twoLevel` shortcut, and that is not the branch a ragged file
takes. `leafModulePathsFromTree` walks parents up to but **not** including the root, so once the file
carries a path deeper than 2 the shortcut is skipped, the bare leaf is attached straight to the root,
and its path is empty. Infomap's own `.tree` format both writes and reads a module of one node as a
bare top-level leaf (`2 0.15 "A" 1`), so a file mixing one of those with a deeper branch is the most
common ragged shape there is — and it went
straight down the object-oriented fallback: `twotriangles_flow.net` with `1:1:1 … 1:2:3` plus that
bare leaf reported **2.714170945 with and without `--non-redundant`** — bit-identical, the flag doing
nothing — against a true L\* of **2.187131226**. That is exactly the defect F38 claims to have
eliminated, on the shape it is most likely to meet.

The fix is the normalization the comment assumed: a top-level leaf gets a synthetic module id (past
every real id and every other synthetic one) and then the ordinary padding. What the first attempt got
wrong is worth recording, because it produced a *plausible* number: treating the synthetic bottom
module as phantom too — discounting it with the pad levels — gave 2.037131226, exactly 0.15 below the
true value, and every self-consistency check still passed (the per-level table totalled it). A
top-level leaf's own module is **not** phantom: it is the module the leaf constitutes, and the three
spellings of one partition must agree.

| tree | base L | L\* | L\* `--entropy-corrected` |
|---|--:|--:|--:|
| `2 "A"` (bare) | 2.714170945 | **2.187131226** | 2.544274083 |
| `2:1 "A"` (explicit module) | 3.014170945 | **2.187131226** | 2.544274083 |
| `2:1:1 "A"` (rectangular) | 3.314170945 | **2.187131226** | 2.579988369 |

L\* cannot tell them apart and the base map equation charges every level, which is the theorem the
padding rests on, now pinned from the empty-path side too. `--entropy-corrected` counts nodes, so the
bare and explicit spellings (four internal nodes) agree and the hand-written pass-through costs one
more, `2.579988369 − 2.544274083 = 1/28 = multiplier/(2·totalDegree)`. The synthetic module has no
`InfoNode`, so its charge goes on the **root** — which is the node `aggregatePerLevelCodelength`
already charges for the root's direct leaf children, so the table still totals the codelength
(twotriangles bare, L\*: level-1 leaf bits 0.150000 + level-2 module bits 0.319806 + level-3 leaf bits
1.717325 = 2.187131).

**What an empty path actually needs — a claim this addendum first got wrong.** The first draft of this
entry said the degenerate case "falls out for free: an all-top-level tree (every path empty) now scores
3.220279696 under L\*, where before it took the fallback and reported base L". Measured on the
pre-change binary `07e63a8afc5d7d1191d1e8d911e300d9`, rebuilt for the purpose: it scores **3.220279696
there too**, with no `ragged tree` line and no fallback, and the same 3.220279696 for the `.clu`
spelling; base L is 4.470950594 for both. Nothing changed for that shape. `initTree` takes its
`maxDepth == 2 || twoLevel` shortcut whenever no path is deeper than 2, and that shortcut routes
through `initPartition`, which gives **every top-level id a real module** — so a depth-1 file arrives
at the stack rectangular and no path is empty. An empty path therefore requires the file to mix a
depth-1 path with one deeper than 2, with no `--two-level`, which is exactly
`twotriangles_top_level_leaf.tree` and exactly the case measured above. "Every path empty" cannot even
arise through `initTree`: `maxDepth` is derived from those same paths, so all-depth-1 always takes the
shortcut. The all-top-level fixture stays, relabelled in the test as a **regression guard** — it passes
unchanged on the pre-change binary, which is what makes it a guard and not evidence.

The lesson is the previous round's, repeated one level down: the false comment that round fixed said
`initTree` normalizes a bare top-level leaf *always*, and the fix's own text said it normalizes
*nothing*. Both are absolutes; the truth is a condition — **only in the flat/two-level shortcut** — and
neither absolute was checked against a binary before it was written.

**3. The restore path made the failure mode worse, not better.** F38 records this as "a sixth, out of
scope". It is worth stating plainly why it could not stay out of scope: before #1002, jazz
`-C -N10 -o json` wrote `sum(modules[].codelength) = 0.0` — obviously broken. After, it wrote
**0.530794** against `"codelength": 6.862755928`: the *last* trial's stale charges, a number a reader
can believe. A hierarchical L\* winner got base-L values instead (powergrid `-C --non-redundant -N5`,
seed 1: 5.129307 against 4.518248787). The console table was right in both cases, being captured from
the live tree of the winning trial — so the file and the console disagreed, which is harder to notice
than both being zero.

`restampColumnarCodelengths` re-scores the restored tree on the columnar stack, on both restore paths
(`restoreBestResult`, and `maybeDeepRepairBest` whose per-level table is *rebuilt* from the tree
rather than captured). After: jazz 6.862760 against 6.862755928 (the 6-significant-figure
`jsonOutputNumber` rounding, followUp (e)), powergrid 4.518248 / 4.508245 / 4.508310 against
4.518248787 / 4.508245903 / 4.508310266 for seeds 1 / 7 / 42. No reported codelength moves. It also
closes the `--parallel-trials` gap in one stroke — those trials run on worker instances, so the main
instance's index term stayed −1 and `getIndexCodelength()`/`getModuleCodelength()` stayed the hybrid;
`runTrialsInParallel` always sets `bestTreeNeedsRestore`, so the re-stamp always runs (powergrid
`-C --non-redundant --parallel-trials -N5`: 5.129307 → 4.518248).

**4. Two smaller mixings.** (a) The columnar index term was cleared *after* `initTree`, but the stale
value is printed by `initPartition`'s `generated {} levels, codelength {:g} + {:g} = {}` line — one
call *earlier* than the reset, not later as the review had it. With
`-vv --non-redundant -c <file> --num-trials 3` on twotriangles, trial 1 printed `0.1 + 2.21417` and
trials 2 and 3 printed `0 + 2.31417`, pairing the previous trial's columnar root charge with this
trial's total. Clearing it inside `initTree` ties its lifetime to the tree it describes and covers
every re-materialization, which is what the reset was for. (b) When `stampColumnarCodelengths` fails
it re-scores the tree with `calcCodelengthOnTree`, but `evaluateColumnarPartition` returned the
columnar L — two objectives in the one branch that exists to keep them together. It now returns the
object-oriented total, sharing the ragged fallback's code (`objectOrientedTreeCodelength`, penalty
included). Unreachable today, both of them.

**What this cost — measured on the phase, because a whole-run A/B could not see it.** The re-stamp is
once per run and only when a restore happens, but it re-scores the whole tree, so it is a real cost on
the large case. The first version of this paragraph quoted **+0.9 % to +1.0 %** over 11 interleaved
reps of web-NotreDame `-d -C -N10`, and the code comment next to the borrow said **+0.4 %** against
**+1.7 %** without it. Neither survives re-measurement, and the two were never consistent with each
other anyway (a claimed halving of +1.7 % is +0.85 %, not +0.4 %) — a check the arithmetic would have
caught before the numbers were written.

The whole-run A/B is the wrong instrument on this machine. Three arms (pre-change tip, tip+re-stamp
with the borrow, tip+re-stamp with a bare `buildFromLeaves`) interleaved in one session, 7 reps each,
`user+sys`, load1m 10–40 throughout: minima **19.69 / 19.93 / 19.78 s**, medians **20.73 / 20.68 /
21.10 s** — the arms' order is different in the two statistics, and the arm that must be slowest has
the second-lowest minimum. A 1 % effect is simply below the floor here.

`--timing-json` reports the restore phase on its own (`best_restore_s`), and that *is* resolvable: 5
interleaved reps per arm, same session and same command (`-d -C -N10 --seed 123`), min/median —

| arm | `best_restore_s` min / median | vs tip | share of an 18.25 s run |
|---|--:|--:|--:|
| pre-change tip (restore, no re-score) | 0.2988 / 0.3041 | — | — |
| + re-score, borrowing the leaf CSR | 0.4984 / 0.5108 | +0.199 / +0.207 s | **+1.09 % / +1.13 %** |
| + re-score, bare `buildFromLeaves` | 0.5825 / 0.5921 | +0.284 / +0.288 s | **+1.55 % / +1.58 %** |

So: the re-score costs about **0.20 s** on this network, **+1.0 % to +1.3 %** of the run once an
independent whole-run A/B on a quieter machine (+1.16 % min, +1.27 % median, 5 reps) is folded in as
the top of the band. The borrow takes **0.084 s** off it — about **30 %** of the re-score's cost, not
a halving. That band is **over the project's 1 % line**, so it is a trade to accept explicitly, not to
wave through: it buys an objective-correct `modules[].codelength`, per-level table and index term in
every file a multi-trial or parallel-trial columnar run writes, and it fires once per run, only when a
restore fires.

**Single-trial runs are almost, but not quite, free of it.** `restoreBestResult` is guarded by
`m_trialsRun > 1`, so `-N1` never reaches it — but `maybeDeepRepairBest` has no such guard and
re-stamps too, so a `-N1` run pays the re-score whenever the deep repair *improves* the winner.
"`-N1` carries none of the new work by construction" is therefore too strong; the guarantee is "unless
deep repair fires". That is read off the two guards, not exhibited: a short scan (jazz, powergrid,
netsci at `-C -N1`, with and without `-2`, six seeds) produced no `-N1` run where the repair improved,
so the case is reachable but not common. Measured anyway: malaria `-C -N1` is inside the noise band
above.

Everything else is inside the noise of this machine: malaria `-C -N10`, air30k `-C -N10`, science2001
`-d -C -N10` and malaria `-C -N1` land between −2.0 % and +2.3 % over 9 reps with **min and median
disagreeing in sign**, which is the signature of load, not of code. Quote those as bands; the point
estimates in the previous round's report (malaria +0.68 %/+1.35 %) sat at the top of a spread an
independent measurement put at +0.45 %/+0.69 % and +2.01 %/+0.35 %.

**The lesson, which is F28's one level down.** Both wrong figures were whole-run percentages of a ~1 %
effect on a machine whose whole-run noise is ±5 %. The fix was not more reps — it was to find an
instrument whose signal-to-noise matches the effect. `best_restore_s` measures the changed phase and
nothing else, and it separates three arms cleanly in 5 reps on a machine where 7 reps of the whole run
separate nothing.

**Still not covered.** `getIndexCodelength()` is objective-correct under `--non-redundant` wherever a
tree is stamped: single-trial, serial multi-trial (the restore re-stamps, so the *best* trial's root
term is paired with the best trial's total — it was the *last* trial's before), and
`--parallel-trials` (through the same restore). It is **not** covered when a caller reads it after
mutating the tree by some other route, since only stamping sets it and `initTree` clears it — the
hard-partition path (`haveHardPartition()`, API-only), where `restoreHardPartition` re-expands the
tree after the stamping, is the concrete case, and it is unverified here. Under `--entropy-corrected`
the term stays the object-oriented one on purpose, for the reason F38 gives.


### F39 — Two codebooks over the same leaves: the `else` that made `--meta-data` delete the memory objective (#1012, 2026-08-15)

`InfomapBase::addColumnarCorrections` attached `MetaCorrection` under `if (haveMetaData())` and
`MemCorrection` under `else if (haveMemory())`. The two predicates are orthogonal —
`haveMetaData()` is `!metaDataFile.empty() || numMetaDataDimensions != 0`, `haveMemory()` is
`stateInput` — so `-C --meta-data` on state or multilayer input scored the **plain state-level map
equation plus the meta term**, with the physical-node codebook absent entirely. Not approximated:
absent. `--meta-data-rate 0` on the reproducer returns the state-level value exactly, and so does a
metadata file whose categories coincide with the found partition (meta term zero); both land on the
value of the *unaggregated* network, never on the aggregated one.

**The measurement that names the defect** is a difference of differences, not a codelength. Build two
networks over identical `*Links`: AGG maps states 1 and 2 to one physical node (and the optimum puts
them in the same module), IND gives every state its own. The physical-node codebook is worth
`L(AGG) - L(IND) = -0.330578512396694`. With `--meta-data` that difference was **exactly 0.0** —
which is what "the codebook is not there" looks like when you cannot see the objective.

**Composition is exact, not approximately exact.** After removing the `else`:

    AGG -C --meta-data  =  2.247219446970401
    AGG -C              =  1.331703102498692   (memory only)
    meta term           =  0.915516344471709   (IND with meta − IND without)
    1.331703102498692 + 0.915516344471709 − 2.247219446970401  =  0.0   (exactly, in double)

and the aggregation saving comes back at full value: `L(AGG) − L(IND)` is `-0.330578512396694` with
and without metadata, residual exactly 0. This is F37's rule read forwards rather than backwards:
`MetaCorrection` **adds** a term carrying its own rate, `MemCorrection` **substitutes** one sum for
another inside the module codebook term. Neither reads the other's quantity, so there is nothing to
double-count. Additive terms compose; substitutions inherit — and two corrections that touch
different terms compose with each other regardless.

**Where the `else` came from, and why it is not policy here.** `initOptimizer` really is exclusive:
`MetaMapEquation` and `MemMapEquation` are sibling `final` classes with different
`DeltaFlowDataType`s (`DeltaFlow` vs `MemDeltaFlow`), so `InfomapOptimizer<Objective>` can hold
exactly one. That is a **type-level constraint**, not a decision anyone made. The columnar core sums
corrections instead of inheriting an objective, so it never had the constraint — the `else` was
transcribed along with the shape of the dispatch. Composing them on the OO side means writing a new
objective class (both sources are `final`, so sharing rather than copying means extracting the meta
term first); that is a separate feature, and until it exists **`-C` and the default engine
deliberately disagree on meta + higher-order input**. That divergence is now pinned by an explicit
test in the `[columnar-differential]` family rather than left as a tolerance someone might loosen.

**Why every existing meta+state test stayed green — the part worth remembering.** Co-location is a
*necessary* condition: the physical-node codebook saves nothing unless two states of one physical
node share a module. `test/fixtures/networks/states.net` shares physical node 1 between states 1 and
4, and the optimum puts them in **different** modules. So the two tests that already ran meta+state
(`test_map_equation_invariants.cpp`, `test_flow.cpp`) were blind by construction, not absent —
2.929701072500 and 2.011405238446 are unmoved by this fix. The gap was never "no coverage"; it was
"coverage on the one shape that cannot see it". Hence the new fixtures
`states_shared_physical.net` / `states_distinct_physical.net`, whose entire purpose is the
co-location, and which are only useful as a *pair*.

**A second bug fell out, invisible at `-N1`.** `restoreBestResult` re-materializes the winning
trial's tree with `initTree`, which recomputes the codelength through the **OO** objective, and only
`if (m_infomap.nonRedundant)` was the columnar value put back. That guard was sound while L\* was the
only objective the two engines could disagree on. With the composition it no longer was: a 2-trial
run printed `2.247219447` to the console and wrote `2.577797959367095` to the `.tree`/`.json` files —
the same run reporting two numbers. It is invisible at `-N1` because the whole block is guarded by
`m_trialsRun > 1`, so anyone validating the fix with a single trial sees the right number and ships a
binary that writes the wrong one at the default `-N10`. Measured on an edit-1-only build: N=1 file
2.247219446970, N=2 and N=10 file 2.577797959367, console 2.247219447 throughout.

The guard is now `if (m_infomap.columnarSearch)` — the engine, not one objective — which is what the
columnar materialization site already documents ("the columnar core is the source of truth for the
search codelength"). 78 benchmark configurations (all 13 benchmark networks × {OO, `-C`,
`-C --non-redundant`} × {`-N1`, `-N10`}, comparing the console `Best codelength` *and* the codelength
written to the output file) are identical to all 12 printed digits between the pre-fix binary
(`md5 b601cf2f6e263c2be5ea1f1d496a77ec`) and this one (`md5 f02736dae6a0e3998c1e35a1565c50b0`). No
benchmark config is meta + higher-order — `lazega`, the only metadata benchmark, is first-order.

**It is not, however, bit-identical, and calling it a "no-op" was wrong.** Read the `-o json`
`codelength` at full double precision and **nine of the 13** `-C -N10` rows *do* move, in the last
ULPs. Full sweep of the benchmark set, `-C --seed 123 -N10 --silent -o json`, pre-fix
`b601cf2f6e263c2be5ea1f1d496a77ec` against the current tip
(`md5 b8af88017f344d105236e09bec0958b3` — `f02736da…` above is the same code with the older warning
string, and a clean rebuild after the comment corrections reproduces `b8af8801…` byte for byte),
sorted by |Δ|:

| config | pre-fix | post-fix | Δ |
|---|---|---|--:|
| web-NotreDame `-d -C` | 5.5685292930834125 | 5.568529293083488 | **+7.55e-14** |
| science2001 `-d -C --preferred-number-of-modules 25` | 8.235585529219229 | 8.235585529219179 | −4.97e-14 |
| powergrid `-C` | 4.7410720563526025 | 4.741072056352614 | +1.16e-14 |
| lazega `-C` | 6.0178602693857055 | 6.017860269385701 | −4.44e-15 |
| science2001 `-d -C` | 7.83343660140164 | 7.833436601401644 | +3.55e-15 |
| jazz `-C` | 6.862755928271481 | 6.862755928271479 | −1.78e-15 |
| netsci `-C` | 4.0545402451477415 | 4.054540245147743 | +1.78e-15 |
| multilayer (example) `-C` | 2.0114052384459713 | 2.0114052384459717 | +4.44e-16 |
| ninetriangles `-C` | 3.385830820341408 | 3.3858308203414076 | −4.44e-16 |

The four rows that are bit-identical: politicalblogs (6.740943136123672), malaria
(7.397501710124526), air30k (5.3924254128857285) and air30k `-d --regularized`
(5.576242406397039). All nine moving rows round to the same 12 significant digits, so nothing
printed anywhere changes — the movement is only visible in the JSON's full precision.

**An earlier version of this entry listed only six rows and called powergrid the largest.** That was
a partial sweep read as a complete one: the three rows it missed (web-NotreDame, science2001, and
science2001 with the preferred-modules bias) include the two *largest* moves, so the "largest" claim
was wrong by 6.5×. The correction is the table above — a full 13-row sweep, whose three added rows
reproduce digit-for-digit across two independent sessions. Lesson worth keeping: an enumeration is a
claim about the rows it *omits* as much as about the ones it lists, and it is only as good as the
sweep behind it.

Both control arms are byte-exact on **all 13** rows, swept the same way: OO (jazz 6.863047469426564,
powergrid 4.758729201129937, web-NotreDame 5.565924767871836) and `-C --non-redundant` (jazz
6.868228367042876, powergrid 4.509265422814488, web-NotreDame 5.517073626480589) — the
`--non-redundant` arms already restored the columnar value before this change. So the movement is
exactly the set the guard newly covers, and it is **the point of the change, not an accident**: the
restored value is now the columnar core's own, which differs from the OO recomputation of the *same* partition in the last
bits because the two engines sum the same terms in different orders. What the run reports is now what
the winning trial optimized and what the console printed. The verifiable claim is "identical to all
12 printed digits"; "bit-identical" is a claim that does not reproduce, and it was the headline
verification claim of this change.

**The warning had to be reworded, not gated.** `--meta-data takes precedence over higher-order
input: the run optimizes the meta-data objective ... without the physical-node codebook` became false
for `-C`. Gating it on `columnarSearch` was rejected for a reason that has nothing to do with this
bug: that string is **master-resident** and `columnarSearch` is not, so the line would be
unmergeable upstream and would conflict at every `sync-master-into-columnar`. It is now worded from
the *objective* rather than from the run — the rule the sibling warnings in the same function already
state — which is true on both engines and on master. It still earns its place under `-C`: the
composed total is the columnar one, but `getIndexCodelength()` and `getMetaCodelength()` are still
materialized through the meta-data objective. The first version of the reworded message also sent the
reader to "the per-level codelength breakdown reported for this run"; that clause is **removed**,
because the columnar per-level breakdown is unreliable in this build — a pre-existing reporting gap,
and not the "always zero" one it was first written up as. Two distinct failures, both measured on the
post-fix binary:

- **Two-level results print all zeros.** `jazz -C` and `states.net -C` (with *and* without metadata)
  print `0.000000` in every cell, `Total 0.000000`.
- **Hierarchical results print a populated but wrong total.** `air30k -C --meta-data <usstate> -N1`
  prints `0.776939 / 3.657179 / 6.192867`, `Total 10.626985`, against `Best codelength 7.580768` —
  and 10.626985 is exactly the **meta-data objective's** score of that same partition
  (10.626984626737512, measured by cross-scoring it with the pre-fix binary). So the table shows a
  real number computed on the wrong objective, not an empty table. Same shape on malaria + pmod8
  (`Total 11.649203` against 9.321316, and 11.649202759236191 is the meta-only score).
  A hierarchical *base* `-C` run is fine — `ninetriangles -C` totals 3.385831, its codelength, which
  is what F34 recorded, and is why "all zeros regardless" contradicted F34 rather than following it.

The sibling branch **`columnar-report-paths`** fixes exactly this class ("the reporting paths the
first pass left on the wrong objective"): on its binary `jazz -C` totals 6.899368 and the air30k
meta run totals 8.207547, each equal to the codelength that binary reports. It will be stacked
underneath this change before either lands, so the clause is removed here rather than repaired here.

**Recorded, not fixed.** (1) Composing the two objectives on the OO engine — see above. (2)
`--regularized` multilayer under `-C --meta-data` still loses the teleport prior: the columnar core
has no `RegularizedMultilayerMapEquation` equivalent, which the correction site has always said is
deferred. (3) Found in passing, **pre-existing and on the default engine**: `air30k -d --regularized
-N10` prints `Best codelength 5.578435633` and writes `5.578461103783` (Δ 2.5e-5). Identical on both
binaries, absent at `-N1`/`-N2`, so it is the same restore-path shape as the bug above but on the OO
side, where the new guard does not apply.

#### F39 addendum — the fix *does* redirect the search on real input, and the trade is not one-signed

The claim above that "in every case the PARTITION is unchanged; only the number moves" is **false**,
and it was false because every fixture it was checked on was a toy. On real higher-order input with a
metadata file the composed objective moves most of the partition. Measured on the same two binaries
(`b601cf2f6e263c2be5ea1f1d496a77ec` pre-fix, `f02736dae6a0e3998c1e35a1565c50b0` post-fix), `--seed
123`, `-C --meta-data`:

| config | states | modules | states whose module changed (after greedy label alignment) |
|---|--:|--:|--:|
| air30k + usstate `-N1` | 13 213 | 57 → 43 | 7 335 (55.5%) |
| air30k + usstate `-N10` | 13 213 | 67 → 23 | 11 478 (86.9%) |
| malaria + pmod8 `-N1` | 2 647 | 85 → 20 | 2 169 (81.9%) |
| malaria + pmod8 `-N10` | 2 647 | 83 → 17 | 2 203 (83.2%) |

**How the metadata files are generated** (no metadata file for these networks exists in the repo or
in `networks/`). `columnar_wip/make-state-meta.py <net-with-*States> <mode> <out.meta>` writes clu
format `"<stateId> <category>"` for every state in the `*States` section. Modes used here:
`usstate` — the two-letter US state code parsed out of the airport's `*Vertices` name
(`"City,ST:Airport"`), 52 categories, real geographic metadata; `phys` — the state's physical node
id; `mod<K>`/`pmod<K>` — `stateId % K` / `physicalId % K`, structure-independent controls. For
multilayer input (`malaria`, `examples/networks/multilayer.net`) the state ids are the ones the
expansion assigns, so the file is generated from `Infomap <net> <dir> -o states` output and then fed
back to the run on the original network.

**Timing: interleaved base/fix, 5 repetitions, min-of-5, wall and CPU.** The machine carried other
builds throughout (load average 20–38), so the control matters: `air30k -C` with **no** metadata —
the configuration the fix cannot reach — comes out at +0.7% wall / +0.3% CPU at `-N1` and +0.1% at
`-N10` with identical codelengths, which is the harness's noise floor.

| config | `-N1` wall (base → fix) | `-N10` wall (base → fix) |
|---|---|---|
| air30k + usstate | 1.089 → 1.080 s (−0.9%) ; 2nd pass 1.064 → 1.083 s (+1.8%) | 10.122 → 11.549 s (+14.1%) ; 2nd pass 9.973 → 11.169 s (+12.0%) |
| air30k + phys | 1.218 → 0.989 s (−18.8%) | 10.308 → 9.727 s (−5.6%) |
| air30k + mod4 | 1.511 → 1.056 s (−30.1%) | 12.287 → 8.553 s (−30.4%) |
| air30k + mod2 | 1.229 → 0.808 s (−34.3%) | 11.126 → 6.878 s (−38.2%) |
| air30k + const (one category) | 1.279 → 0.886 s (−30.7%) | 9.576 → 5.910 s (−38.3%) |
| malaria + pmod8 | 1.067 → 0.981 s (−8.0%) | 6.458 → 5.498 s (−14.9%) |
| air30k, **no metadata** (control) | 0.691 → 0.696 s (+0.7%) | 4.820 → 4.825 s (+0.1%) |

CPU time tracks wall within 0.5 pp everywhere except the two contended reps that min-of-5 discards.
So **the cost is metadata-dependent and not one-signed**: −38% to +14%. The only slowdown that
reproduces is `air30k + usstate` at `-N10`, **+12% to +14%** across two passes — over the 1% bar, so
it needs the maintainer's approval, which has not been given. The review's +48% at `-N1` did not
reproduce with any of the five metadata assignments above (its metadata file was not specified, so it
could not be used); the closest `-N1` numbers here are −34% to +2%.

**Quality, scored like for like.** The two binaries optimize *different objectives*, so comparing
their reported codelengths is not a quality comparison. Scoring both partitions under the **composed**
objective (`fix --no-infomap -c <partition>_states.tree`, an exact round trip — each partition
re-scores to its own search value):

| config | composed L(pre-fix partition) | composed L(post-fix partition) | Δ |
|---|--:|--:|--:|
| air30k + usstate `-N1` | 8.163175 | 7.580768 | **−0.582 (−7.1%)** |
| air30k + usstate `-N10` | 8.150495 | 7.422153 | **−0.728 (−8.9%)** |
| malaria + pmod8 `-N1` | 9.241098 | 9.321316 | **+0.080 (+0.87%)** |
| malaria + pmod8 `-N10` | 9.237589 | 9.291151 | **+0.054 (+0.58%)** |
| malaria + mod4 `-N10` | 8.949729 | 9.828636 | **+0.879 (+9.8%)** |
| malaria + pmod2 `-N10` | 8.427893 | 8.444542 | **+0.017 (+0.20%)** |

On air30k the composed objective is both a better objective and better optimized. On **malaria it is
not optimized as well**: the composed search lands above the value the *pre-fix* partition already
achieves under the same composed objective, on all three metadata assignments tried. The arithmetic
says why, and it closes exactly: the pre-fix malaria partition has **zero** co-located states (no
physical node has two of its states in one leaf module), so the physical-node codebook saves nothing
on it and its composed score equals its meta-only score to 1e-15. The composed search leaves that
layer-pure basin for cross-layer merges worth 2.324167 bits of codebook saving and pays more than
that back elsewhere.

**Each plogp figure belongs to one partition, not to the network.** `Σ plogp(aggregated) − Σ plogp(state)`
is a property of the tree it is computed on, so every figure below is tagged with the partition it
was computed from; it is also exactly the gap between the two scorers on that same partition
(meta-only minus composed), which is how each row is checked:

| partition | `-N1` | `-N10` |
|---|--:|--:|
| air30k + usstate, **pre-fix** | 0.044372 (8.207547 − 8.163175) | 0.048964 (8.199459 − 8.150495) |
| air30k + usstate, **post-fix** | 3.046216 (10.626985 − 7.580768) | 3.643979 (11.066132 − 7.422153) |
| malaria + pmod8, **post-fix** | 2.327887 (11.649203 − 9.321316) | 2.324167 (11.615318 − 9.291151) |

The three figures quoted in the paragraph above (0.048964 / 3.643979 / 2.324167) are the **`-N10`**
partitions'; the `-N1` partitions give 0.044372 / 3.046216 / 2.327887. The arithmetic closes on all
six, which is the point — but quoting one of them without naming its partition reads as a property of
the network, and it is not one. So this is a **search** problem on the richer objective, not an
objective error — but it means the change is not "quality up, time up"; on malaria it is quality
*down* under its own objective.

`examples/networks/multilayer.net` is structurally blind to the whole thing: with `phys`, `pmod2` and
`mod2` metadata its optimum still puts state 0 and state 3 (both physical node 1) in different
modules, so the physical-node codebook saves nothing and both binaries return 3.596368 / 2.929701.
That is the same reason `states.net` is blind (co-location is necessary), and it is worth stating
because it is the committed multilayer fixture.

**The benchmark set cannot see any of this**, and that is the coverage gap to close: no row in
`columnar_wip/benchmark-networks.md` is meta + higher-order (`lazega`, the only metadata row, is
first-order; `air30k`, `malaria` and `multilayer` are higher-order without metadata). Proposed row —
not added here, because the row obliges the performance snapshot to carry its numbers and that file is
being rewritten from a central benchmark run:

| network | path | run flags | directedness | type | size |
|---|---|---|---|---|--:|
| air30k (meta + states) | `networks/states/air2011/air30k.net` (+ `networks/states/air2011/air30k_usstate.meta`) | `--meta-data networks/states/air2011/air30k_usstate.meta` | undirected | **state / memory + metadata** (both codebooks) | 183 physical · 13 213 state nodes |

The metadata file itself is **not committed**: at 13 213 lines it is larger than any fixture in the
repo, and the network it keys is not in the repo either (`networks/` is a symlink to a data directory
outside it), so the row's fixture belongs next to the network, generated by the committed
`columnar_wip/make-state-meta.py`:

```
python3 columnar_wip/make-state-meta.py networks/states/air2011/air30k.net usstate \
        networks/states/air2011/air30k_usstate.meta
```

**Still not measured:** peak memory on any of these configurations, and `-N10` timings on the
`--regularized` multilayer arm (which is scored without the teleport prior under `-C` anyway).

**F39 addendum — the proposed row was added, and then compared with OO as if like for like
(2026-10-14).** The air30k (meta) row went into the benchmark set as proposed above, but the "OO vs
columnar" table then quoted it with a delta: #1077's snapshot had columnar 7.42215327 against OO
8.43783233, "−12.04%". That compares the composed objective with OO's meta-only one. While OO never
finished the row (#1134) the cell read "did not finish" and the question did not come up; #1142 fixed
#1134, the master sync through #1162 (F69) measured the row on OO again, and cross-scoring reproduces
this finding's gap on the fetched input. Columnar's `-2 -N10` partition: 7.416311014 bits composed
(`-C`), 11.09228388 meta-only (OO), a gap of 3.676. OO's own partition: 9.118912583 composed, 9.225476493
meta-only. Without `--meta-data` the two engines agree on both partitions to every printed digit
(6.727034479 / 8.191237089), so the gap is the objective and not the reading of the state-level `.clu`.
The OO tables now show the row without a delta, labelled as the other objective.

### F40 — The lossy noise credit is derived against L, not L\*; the multiplier belongs inside the gate (#1011, 2026-08-15)

F37's item (2) filed `LossyCorrection` as "the same defect in kind, needs its own derivation". It does,
and this is it — together with the reason the derivation is recorded here rather than shipped.

**The defect.** `LossyCorrection::moduleCost` is `max(0, (plogp(F_m) - S_m) - lambda*H_m)` with
`S_m = sum_{leaf in m} plogp(f_i)`, summed and negated by `hierarchicalCorrection`. When the gate is
open the correction hands `S_m` back at coefficient exactly **+1**. That is precisely what
`scoreStackBase` charged (its level-1 block collapses to `plogp(T) - plogp(qExit) - S_m`), so under the
base objective the two cancel and the credit is right. `scoreStackNonRedundant` charges `S_m` at
`nrLeafCodebookRate(p, qEnter, qExit) = 1 + qEnter*qExit/(p*(p+qExit)) >= 1`, so under L\* only one of
the `rate_m` units is returned and a residue `-(rate_m - 1)*S_m` is left standing.

The tell is that the credit is **objective-independent**. On
`test/fixtures/networks/lossy_benchmark.net` with `test/fixtures/clusters/lossy_benchmark.clu`,
`--no-infomap`, lambda 1:

| flags | codelength |
| --- | --- |
| `-C -2` | 2.818018368324836 |
| `--non-redundant -2` | 2.760173664591089 |
| `-C --lossy` | 2.4099867595799425 |
| `--non-redundant --lossy` | 2.3521420558461954 (reported today) |
| `--non-redundant --lossy`, derived | 2.3383174785435856 |

`L - J = 0.4080316087448934` **bit for bit under both objectives**, while the three modules' rates are
1.0021645021645023 / 1.0075757575757576 / 1.011111111111111. A correctly derived credit cannot be the
same number twice; only a hardcoded coefficient 1 produces that. The residue closes:
`sum_m (rate_m - 1)*l_m = 0.0138245773`, and `0.4218561860475034 - 0.4080316087448934 = 0.0138245773`.

**The derived form.** For a level-1 module with flow `p`, `qEnter e`, `qExit x`, `T = p + x`,
`l = plogp(p) - S`, the exact code costs `nrEnterWithin(p, e, x, S)` and the noise code — the same L\*
module with its node set collapsed to one shared codeword — costs
`nrEnterWithin(p, e, x, plogp(p)) + lambda*H`. `nrEnterWithin` is affine in its last argument, so the
difference factors cleanly:

```
correction_m = -max(0, rate_m * l_m - lambda * H_m),   rate_m = nrLeafCodebookRate(p, e, x)
```

Two things about that expression matter more than the arithmetic:

- **The multiplier sits INSIDE the `max(0, .)`, and multiplies `l_m` only, not `lambda*H_m`.** It moves
  the **gate**, not just the accounting: under L\* a module is noise iff `rate_m*l_m > lambda*H_m`. This
  is the difference from #1010/`MemCorrection`, where the rate was a mechanical outer re-weighting of a
  quantity whose sign was already decided. Getting this wrong would give an achievable-but-not-minimal
  J rather than a plainly wrong one, which is harder to notice.
- **F37 (2) addendum — the worry that blocked it was unfounded.** F37 argued this was "not a mechanical
  re-weighting" because `l_m` is normalized by `p_m` and not by `T`. The algebra dissolves that: the
  substitution `S -> plogp(p)` is the same substitution in *both* halves of `nrEnterWithin`, so the
  T-normalization is already carried inside `rate`, and no re-expression of `l_m` is needed.
  `lambda*H_m` is untouched — distortion is a property of the walk, the same argument that cleared
  `MetaCorrection`.

**How wrong it is, and when.** The exact discriminator is: the reported J is wrong iff some module has
`rate_m > 1` **and** `rate_m*l_m > lambda*H_m`. `rate_m > 1` alone is necessary but not sufficient, and
neither condition is universal — two verified silent cases:

- **Zero boundary flow.** Two disjoint 4-cliques partitioned into their components: `rate == 1` exactly,
  and `-C --lossy` and `--non-redundant --lossy` both give 1.584962500721156.
- **Closed gate.** lambda 5 on lossy_benchmark: reported, derived and plain L\* are all
  2.760173664591089 despite rates 1.0022 / 1.0076 / 1.0111.

The error is `sum_m [max(0, r*l - lambda*H) - max(0, l - lambda*H)] >= 0`, so the reported J is **never
below** the correct one. Measured magnitudes. The "reported" column is the shipped feature build at
`d88f1c77` (`md5 32d7f08ccd5dbfeab91439f3bb568f2c`); the "derived" column is a throwaway build of that
same commit with fix step 1 only — `hierarchicalCorrection` summing
`max(0, rates[m]*(plogp(F_m) - flf_m) - lambda*H_m)` when `leafCodebookRates()` is non-empty —
(`md5 c0ddbff71d83d6bc73fa63f4f58ee69f`), cross-checked against a from-scratch model of the objective.
Both binaries were built and run in the session that revised this note; where the model and the build
disagree it is in the last ulp (`2.338317478543585` vs `2.3383174785435856`) and the build's value is the
one quoted:

| case | reported | derived | error (as a fraction of the reported value) |
| --- | --- | --- | --- |
| lossy_benchmark, fixed partition, lambda 1 | 2.3521420558461954 | 2.3383174785435856 | 0.59% |
| lossy_benchmark, `-N5 --seed 123`, lambda 2.58 | 2.760173664591089, `# noise modules 0 of 3: (none)` | 2.7579154218173167, module 3 is noise under the derived gate | 0.08%, and a **decision inversion** |
| ring of 10 two-node modules (`rate == 7/6` exactly), lambda 0.9 | 3.569925001442311 | 3.403258334775644 | 4.7% |
| same ring, lambda 1.05 | 3.6699250014423113, 0 noise modules | 3.553258334775644, all 10 noise | 3.2%, full inversion |
| jazz, 6-module partition rescored at lambda 1 | 6.189292031495019 | 5.983830576189069 | 3.3% |

The two rows that need a recipe: the **ring** is a 20-cycle with unit weights (`i -- i+1 mod 20`) clustered
into the ten adjacent pairs `{1,2}, {3,4}, …`, scored with `--non-redundant --lossy --lambda <λ> -c <clu>
--no-infomap`. The **jazz** row is `networks/arenas-jazz.txt`, partitioned by `-C --lossy --lambda 1.5 -N5
--seed 123` (6 top modules, `--clu`) and that `.clu` then rescored with `--non-redundant --lossy --lambda
1 --no-infomap`; plain L\* on the same partition is 6.836565239275705. An earlier draft of this row quoted
6.31061782556533 / 6.082232142189095 against a plain L\* of 6.858483286533167, from a jazz partition no
recorded command reproduces — the numbers here are the ones the two named commands print. Note what the
jazz row does *not* show: both builds still print `# noise modules 3 of 6: 1 2 3`, because the printed set
comes from the base-flavoured `noiseTopModules()`, which fix step 1 does not touch. That is the reporting
gap, and it is the next paragraph's point rather than a property of the derivation.

**The search trajectory does not change.** `m_nonRedundant` is read in exactly two places in all of
`src/` (`ColumnarObjectiveScore.cpp:253` and `:270`), so L\* never enters the leaf move loop — it scores
structural operators only, which is what `--non-redundant-exact` documents. Every partition tried
pre/post the patched build was bit-identical. So the honest claim is **"the reported J moves by
0.6-5% and the reported noise set can be wrong"**, not "the search optimizes a different objective".

**An invariant is already violated today.** `test/cpp/test_lossy.cpp` asserts
`J == rate + lambda*distortion`. At lambda 1.5 on lossy_benchmark the tree headers read

```
-C --lossy               # lossy lambda 1.5 J 2.65399 rate 2.42322 distortion 0.153846   -> 2.653989 == J
--non-redundant --lossy  # lossy lambda 1.5 J 2.59615 rate 2.42322 distortion 0.153846   -> 2.653989 != J
```

off by exactly `L - L*`. The test passes only because it has never run an L\* arm — and it cannot be made
to. `INFOMAP_TEST_ENGINE` (`test/cpp/TestUtils.h:68`, wired up by `add_infomap_columnar_contract_test` in
`CMakeLists.txt:187`) takes exactly two values, `oo` and `columnar`; there is no L\* analogue, so a
`[columnar-contract]` re-run adds `--columnar` and never `--non-redundant`. **The rejection this PR adds
makes that permanent until #1011 lands**: with `--lossy --non-redundant` throwing, no test can score a
lossy assertion under L\* at all. That is the right trade — a wrong number withdrawn beats a wrong number
asserted — but it means the ready-made failing test (a `--non-redundant --lossy --lambda 1.5` arm on the
`J == rate + lambda*distortion` case, which fails today at 2.59615 against 2.653989) can only be added by
the PR that lifts the rejection. It belongs in #1011's definition of done, not before it.

**Why this PR rejects the combination instead of shipping the derivation.** The objective is derived and
verified; the **reporting layer is not built**. `InfomapBase::noiseTopModules()` gates on
`loss > lossyLambda * lossyEntropy`, i.e. the base comparison, and `getLossyRate()`/
`getLossyDistortion()` come from the object-oriented `LossyMapEquation`, i.e. the base decomposition.
Both read per-module aggregates off the `InfoNode` tree and have no access to L\* boundary rates. With
only `hierarchicalCorrection` re-weighted, lossy_benchmark at lambda 2.58 prints
`J 2.75792 rate 2.81802 distortion 0` next to `# noise modules 0 of 3: (none)` — a J strictly **below**
plain L\*, with an empty noise set and zero distortion. Today's output is wrong but internally
consistent; that half-fix is wrong *and* self-contradictory, which is worse. So `--lossy
--non-redundant` now throws in `applyAndValidateLossyInteraction`, and the derivation waits here for the
PR that also makes `noiseTopModules()` and the rate/distortion accessors L\*-aware.

**Checked and benign, so nobody re-checks it.** `getLossyOneLevelLossless()` is `H(p_alpha)` — objective-
and lambda-independent — and needs no L\* variant. `--lossy` does **not** force undirected flow: it
*rejects* directed and non-undirected flow models and forces `twoLevel`. The practical consequence is
the same (`qEnter == qExit`), but the mechanism is a rejection, not a coercion. Sliced sub-optimizers are
self-consistent: `setNonRedundant` is never called on the sub-optimizer, so a sliced `LossyCorrection`
sees `leafCodebookRates() == {}` and stays at coefficient 1, matching the sub-core's `scoreStackBase`.

**The parse-time check is live, unlike its neighbour.** `Config::lossy` and `Config::nonRedundant` are
both plain parsed flag targets, populated before `adaptDefaults()` runs, so a validation-time check
fires. The `stateInput || multilayerInput` rejection two lines above it is the dead-check trap of F35:
those fields are set by `configureNetworkMode()` when the network is *read*, and no option sets them.

### F41 — A warm start is not a refinement, and every operator the engine skips "because it never pays" pays on a seed it did not build (#824, 2026-08-19)

`-C -c` was **bit-identical** to `-C` on every input tried — 51 of 51 seed/network/mode combinations in
the batch below. `columnarPartition()` built its optimizer from the leaf network and never looked at the
InfoNode tree, so a soft `--cluster-data` partition was read, echoed in the options banner, and then
discarded without a warning. On the Jelena state network
(`network_N256_om6_nc64_E100000_mu10_sample1.net`, `-2d`, `--seed 123 -N1`) the planted partition
evaluates at **6.930934993** under `-C --no-infomap -c`, and `-C -c` returned **7.810478411** — 12.7%
worse than its own input, and to the digit what `-C` returns with no seed at all.

**The seeding primitive already existed; what was missing was the search after it.**
`seedHierarchyFromLeafPaths` has been in the engine since the evaluation path needed it (F38), and
`deepRepairColumnarBest` already used it to re-enter the search from a materialized tree. Missing were
the route from the InfoNode tree into it, and a decision about what to *run* once seeded. Four things
had to be got right, and only the first is obvious.

**1. Rectangularization must not throw the seed away.** The stack holds one module level per leaf, so a
ragged tree has to be squared up. Truncating to the **mode** depth wins or ties all five ragged trees in
the benchmark set and is the cheapest (web-NotreDame 4.4s against 11.2s for padding to the maximum and
5.8s for keeping only the finest level, both of which hand the up-build a far finer bottom). The table is
in `columnarSeedPathsFromTree`.

**2. The split operator is the point, and its gate had to be lifted.** `splitTopModules` returns 0
unless a module-move-capable correction (Mem/Meta) is attached, on the argument that "merge overshoot
only exists where a correction drives the aggregation".

**3. So did the merge operator's.** `mergeLeafModulesWithinParents` returns false with no corrections
attached because "any merge only raises the codelength". Same premise, same flaw, and it cost more than
the split gate did: a 32-triangle ring seeded with its own planted partition (one module per triangle —
over-fine, so adjacent triangles want merging) came back **unchanged** at 3.652410119 under `-2`, 2.3%
above the 3.569591891 the same run finds from scratch. With the gate lifted it reaches
**3.566165627** — below the from-scratch search and below `OO -c` (3.60767667). That ring is now
`test/fixtures/networks/clique_ring.net`.

  The generalization is the useful part: **both gates encode the premise that the partition came out of
  this engine's own aggregation**, which has already settled every module-level move, so the only
  overshoot left is what a correction introduces. An externally supplied partition has no such
  provenance — it can be over-coarse (wants splitting) or over-fine (wants merging) under the plain map
  equation. Both operators compute a full base-objective delta and are gated on the true stack
  codelength, so the gates were never protecting correctness, only cost. One flag (`m_externalSeed`)
  lifts both for the seeded path and leaves engine-produced partitions bit-exact.

**4. Polishing cannot move a level boundary.** Neither operator that acts on a seeded stack — the
two-level interleave, or the interior-layer refinement — adds or removes a level, so a seed whose
*shape* is wrong for the objective traps the search at its own depth. Powergrid seeded with its own tree
truncated to 3 levels settled at **4.965670587** against 4.75504777 unseeded. Three pipelines were built
and measured against each other over the flat-seed hierarchical rows:

  (These three arms were measured while choosing between them, i.e. before item 3 lifted the merge
  gate. They compare pipelines against each other on one binary; they are not numbers to reproduce
  against the shipped one, which is better than all three on the rows where merging is what helps.)

  | seeded hierarchical pipeline | powergrid, coarse flat seed | air30k, perturbed flat seed | science2001, perturbed flat seed |
  |---|--:|--:|--:|
  | polish, then grow levels **above** the seed | 5.018444273 | **5.392743628** | 7.871545739 |
  | polish, then re-derive **below** the seed | 4.978133607 | 5.393608612 | 7.950085457 |
  | **below, then rebuild above it** | **4.749296398** | 5.393608612 | **7.843424549** |

  Growing upward keeps the seed as the finest level, so a coarse seed can never be refined: it costs up
  to **+6.2%** on powergrid (`pg-rand2 hier`: 5.043027402 against 4.749355). Re-deriving below without
  rebuilding above leaves the seed's own top level in place, which is what caps science2001 at 7.95.
  Doing both — sub-cluster each seed module's leaf set from singletons, so no building block crosses a
  seed module, then run the ordinary enter-flow up-build over those blocks — wins or ties everywhere
  except air30k (giving up 0.0065–0.038%) and is usually also *faster*, because the discarded arm was
  the expensive one. Applied to the deep branch too it turned `pg-cut3` from 4.965670587 into
  4.777177752 and `sci-cut3` into a win at 7.831943521, below both engines' from-scratch runs.

  Stated as one rule: **the seed fixes where the search starts and at what granularity; the structure
  above it is rebuilt.** That is also what the object-oriented warm start does, once you read it —
  `coarseTune` re-derives sub-modules inside each module with a sub-Infomap and the recursion rebuilds
  what sits above them, so OO does not preserve the seed's levels either.

**And a guard, because none of the above can promise what the issue asks for.** The seeded search is
gated on the true stack codelength, so it never comes out above the **seeded stack** — but a squared-up
ragged tree is not the input partition, so that promise does not reach the input. web-NotreDame with its
own object-oriented tree (depths 3–12) is the case: the tree scores 5.566025331, better than either
engine's from-scratch run, and every squaring left the seeded search between 5.5828 and 5.6300. So the
run now also scores the input tree itself — once per run, and only when squaring changed something,
since otherwise the seeded stack already prices it — and hands the input back untouched when nothing beat
it. `-C -c` on web-NotreDame now returns the input's 19 modules at 12 levels and 5.566025331. That is
also the only path by which a ragged tree can be returned exactly as given, the stack being unable to
hold one.

**The object-oriented arm is the weaker warm start, not the stronger one.** Parity was the goal, so:
`OO -c` **collapses to a single module** on a seed far from any optimum — powergrid with a random 2-,
10- or 200-module seed returns **12.00440383 with 1 module** (science2001 9.754829232, air30k
6.21487022), where the seeded columnar path returns 4.74–4.75. Over the 51 combinations `-C -c` beats
`OO -c` on **48** and loses on 3: `pg-cut3` (+0.22%), `sci-split` (+0.033%) and `sci-pref3` (+0.027%).
It is faster than `OO -c` in almost every row (jelena `-d`: 2.0s against 14.9s).

**What the semantics cost, stated plainly.** `-C -c` continues from the seed and does *not* also run a
from-scratch search, so where the seed is a worse starting point than singletons the result is worse than
`-C` without `-c`: 10 of the 51 combinations, by 0.0014% to **0.47%** (`pg-cut3`; the rest are ≤0.06%,
nine of the ten on science2001). That is inherent to warm-starting and OO has the same exposure on the
same rows. A best-of-two variant (seeded arm plus from-scratch arm, keep the lower) was built and
measured — it removes all 10 — and **rejected**: it is a second search per trial, it is not what
`--cluster-data` means, and it is not what the object-oriented engine does.

**A regression test on a symmetric network cannot pin the search's own answer.** The clique-ring fixture
this finding added (32 identical triangles in a ring) is maximally tied, and the first version of the test
pinned all three arms. CI disagreed on exactly one of them: the FROM-SCRATCH `-2` result came out
3.5695918914487512 on macOS clang and on every `OPENMP=0` build, and 3.5675… on gcc and MSVC with
`-fopenmp` — three jobs red, one assertion each. **The columnar core contains no OpenMP** (grep for
`_OPENMP` under `Columnar*` finds nothing) and `innerParallelization` defaults off, so this is not a
parallel-nondeterminism story: `-fopenmp` changes floating-point codegen, and on a network where the
merge candidates are exactly tied, that decides which pair of triangles the aggregation merges first. The
SEEDED arm has no such freedom — it starts from the planted partition — and its 3.5661656266226012 held
on all five CI toolchains, as did the input partition's own score. So the test pins those two and asserts
the from-scratch arm only relationally. Worth remembering for any future fixture chosen because the
greedy search fails on it: the properties that make it a good demonstration also make its own answer
unstable.

**Also fixed in passing.** `padLeafPathsToUniformDepth` called `resize(maxDepth, paths[i].back())`,
whose fill value aliases an element of the vector being resized — dangling if the growth reallocates.
Both it and the new helper copy the id out first.

### F42 — The memory objective has a GROUP hysteresis no pairwise operator crosses; the group proposal lives in the block graph's own flow structure (2026-08-19)

Follow-up to the #1028 Jelena rows: `-c` with the planted partition reaches 6.87, but the FREE `-C -2d`
search lands at **7.810 with 3585 modules** (om6) and **7.989 with 1 module** (om5) — the same seed-123
binary, over a bit worse than the planted partition's own `--no-infomap` score (6.931 / 6.902). Both free
end states are *fixpoints of every operator in the engine*: the leaf move loop, the module-level
aggregation passes, the pairwise merge (`mergeLeafModulesWithinParents`), the split, the descending
in-trajectory repair. Two failure modes bracketing the same missing optimum is the signature worth
remembering.

**Why the search cannot get there.** These networks have ~200 state nodes per physical node and **zero
links between co-physical pairs** (checked: 0 of 4.9M/5.7M pairs). The mem correction's reward for
folding co-physical flow together is superadditive in module size, so the augmented optimum wants ~20
modules of ~2500 states — reachable from the fragmented state only by merging ~150 fragments *at once*.
Every pairwise fragment merge is uphill (om6 stalls), while on om5 the same superadditive pull, being
community-blind (only 20% of co-physical pairs share a planted module), snowballs the module passes
straight through every community boundary into one module. Three dead hypotheses, so nobody re-tries
them: (1) **co-physical move candidates** (`COL_COMERGE=all/seeded`, the F-era knob) change nothing that
matters — om6 7.810 → 7.808, om5 unmoved, at up to 15× the trial cost; the barrier is group-level, not
candidate-level. (2) **Probing the module graph with its own (inherited) flows** is the Louvain
equivalence — module-level moves on the original network ARE unit moves on the aggregated graph — so a
probe of the converged partition's module graph returns all singletons by construction. (3) The
**hierarchical up-build's top level** is not the community structure either (purity 0.77 vs planted;
flattening it scores 7.83–7.84).

**What works: cluster the block graph as its own network under the enter-flow transform, then gate.**
The planted communities are plainly visible in the *inter-block* flow structure (mu = 0.10): a plain
first-order two-level of om6's 3585-fragment graph finds 24 groups of ~2100–2500 states at state-weighted
purity 0.936. The regroup probe does this in-engine after the aggregation converges: probe the finest
retained trajectory level with `flow := enter` (the up-build's super-network semantics; with true flows
see dead hypothesis 2), walk a **multi-scale ladder** (re-aggregate by the found grouping, probe again —
one probe stops at the base objective's own resolution on a sparse block graph: om5's 11049 blocks probe
to 4412 groups, nowhere near 20), and offer every rung as a candidate under the true objective,
keep-best. Two details carried the last percents: the candidate polish is a seeded move loop at **block**
granularity (whole-rung moves cannot fix intra-rung impurity: om6's best rung scored 7.99 polished at
rung granularity, 7.17 at block granularity), and it runs **purify-only** (`m_noEmptyTargets`: no
empty-module targets, otherwise the polish re-fragments a coarse impure seed back into the basin the
ladder was built to escape — om5's rung-2 candidate went K 45 → 645 with empty targets on).

**Result** (seed 123, `-C -2d`): om5 **7.989 → 6.868** (280 modules), om6 **7.810 → 6.886** (443);
`-N10` lands 6.868 / 6.887 on both `-2d` and `-d` — within 0.2% of the planted-seeded 6.858 / 6.873,
with no planted knowledge. Gated on module-move corrections, so every base network is bit-identical
(verified: 32 of 32 configurations vs the #1028 binary). `COL_REGROUP=off` is the A/B baseline.
Residual: `-C -d -N1` (hierarchical, single trial) stays in the bad basin (7.88 / 7.48) — the fine-blocks
bottom skips the probe (`maxAggPasses != 0`) and a single trial has no flat-first arm; any `-N2+` or `-2`
run is covered.

### F43 — The once-per-run winner repair never ran at -N1, and would have "repaired" --no-infomap (2026-08-19)

Found while wiring F42's probe into the winner repair: `maybeDeepRepairBest` reads `result.bestTree`,
which the serial path fills **only when `-N > 1`** (`updateBestResult` guards the copy — at `-N1` the
in-memory tree IS the winner and nothing needed it before #889). At `-N1` the pre-sized placeholder
entries `(state 0, empty path)` tripped `deepRepairColumnarBest`'s tree-mismatch guard, so the #889
deep repair — measured and shipped as a winner-repair that "amortizes with -N" — has silently never run
for any single-trial mem/meta run. Fixed by materializing the winner from the in-memory tree. The fix
un-masked a second hole: with a real tree at `-N1`, the repair also ran on **`--no-infomap`**
evaluations and returned a better partition than the one the user asked to score (the fixed-partition
differential test caught it: metadata case scored 3.34 against the OO arm's 4.29). `--no-infomap` now
gates the repair explicitly. Single-trial mem/meta runs pay the repair they were always supposed to pay
— om5/om6 `-2d -N1` go from ~1.1 s to ~2.1–2.6 s *and* from 7.1–7.9 to 6.87–6.89 bits; timings for the
benchmark set are in the PR snapshot.

**F42 addendum — the ladder behind a detector (same day).** The first shipped shape ran the full
pass-1-blocks ladder in every trial, which cost the healthy state networks +2..11% at `-N10` (air30k
`-2` +8.8%) for zero codelength change there — Daniel rejected the balance. Three variants were
measured before the final shape: (a) an early stop after two consecutive rejected rungs (the winner is
empirically rung 0–1; quality bit-identical on om5/om6) does not remove the dominant cost, which is
the rung-0/1 probe + block-granularity polish itself; (b) basing the ladder on the CONVERGED partition
(a few hundred units) instead of the pass-1 blocks is nearly free but gives back 0.3–0.5% on om5/om6 —
the converged units are too coarse to purify; (c) escalating from (b) to the blocks ladder when a
cheap-ladder rung is accepted misfires, because healthy networks accept marginal (~0.01%) rungs too.
THE FINAL SHAPE: the converged-base ladder runs as a pure DETECTOR — its accepts are always rolled
back — and only a SUBSTANTIAL win (> 0.1% of the codelength; the pathology's wins are 2–9%, a healthy
network's ~0.01%) escalates to the full pass-1-blocks ladder from the untouched state. Because the
ladder consumes no shared RNG state and everything downstream re-derives from bestTop, a run whose
detector stays quiet is BIT-IDENTICAL to the pre-probe engine: verified on air30k (`-C`/`-2`),
malaria, air30kmeta `-2`, lazega, multilayer at `-N10`. Interleaved min-of-3, loaded machine (load ~9,
ratios still paired): air30k `-N10` +1.7%/−1.0%, reg +0.9%/+0.2%, meta +0.4%/+1.8%, malaria
−2.8%/−1.7% — noise-level, against +2..11% before. om5/om6 quality kept or improved: `-2d -N1`
6.867282833/6.886461009, `-N10` 6.867282589/6.887275396. The residual ±0.01% on air30kreg
(`-C`/`-F`/`-2` +0.009..0.012%) and air30kmeta (−0.0002%) comes from the winner repair's fresh-split
sub-optimizers now running the ladder inside over-merged modules — once per run, not per trial.

**F42 second addendum — the size floor, and a measurement correction (2026-08-20).** Two review
findings from Daniel. (1) **The comparison tables' "old" times were wrapper artifacts**: the old arm
WAS the branch tip binary, but the harness timed the whole process, and ~30 ms of startup swamps every
sub-0.1 s row — lazega/multilayer read 0.04 s where the snapshot convention says 0.01 s, which looks
like a wrong baseline. The instrument is now `--timing-json`'s `timing.total_s` (the engine's own
wall), written into CLAUDE.md along with: always compare against a fresh build of the branch tip, warn
and explain every old→new regression on either axis, and NEVER quote a codelength change without the
time change on the same rows (or vice versa) — every gain/change/drift must carry its axis (bits, s).
(2) **The remaining once-per-run costs failed the rules and had a better fix.** With engine timing the
winner repair's fresh splits — every module's sub-cluster running the arm's detector — cost malaria
`-C -N10` +5.2% in time for exactly 0 change in bits (~140 sub-detectors at ~1 ms), and the same
sub-ladders were the source of regularized air30k's +0.009..0.012% bits drift. A "significant time
increase without codelength gain" is auto-reject, so instead of reporting it: the arm now has a SIZE
FLOOR (1024 leaves) — the hysteresis needs hundreds of co-attribute leaves per would-be group, so
below the floor the pre-probe engine already handles everything the ladder could offer, and the cost
was never one ladder but the count of small ones. With the floor, EVERY healthy benchmark row is
bit-identical to the tip in bits (air30kreg -C/-2/-F and air30kmeta included; air30k's -N1 −0.014%
bits ladder nibble also reverts to identical), and the only differing rows are the intended ones:
malaria/lazega `-N1` (repair fix, −1.20%/−0.43% bits) and the jelena family (unchanged by the floor:
om5 -2d 6.867282833 bits at -N1). The om5 12224-state super-group split that motivated sub-optimizer
participation is above the floor and keeps working.

### F44 — Strip-to-what-contributes: the pathology signal was already in the search (2026-08-21)

Daniel's review push: don't work around the feature with constants (the 1024-leaf floor, repair at
every -N) — find what actually contributes and strip the rest. Contribution evidence, all seed 123:

- **Base objective has no such basins in practice.** Force-enabling the ladder for base (throwaway
  COL_REGROUP_FORCE build) leaves powergrid / netsci / science2001 `-2 -N10` bit-identical in bits
  while costing up to +26% in time (science2001) — it never finds a winning group, and it does not
  touch powergrid's +0.66% bits gap vs OO (a different, finer-grained search difference). Theory
  matches: the base group reward is bounded by the index codebook (≲ log2 K bits) and the up-build
  already harvests it via the same enter-flow transform; the mem substitution scales with co-physical
  flow MASS. The corrections gate is where the physics lives, not protectionism.
- **wikispeedia (added to the benchmark set, `../../networks/examples/wikispeedia_states.net`,
  300 physicals / 6475 states / order 2 / mean 21.6 states-per-physical / zero co-physical links like
  every order-2 network, air30k included) is HEALTHY**: old and new bit-identical in bits at `-N10`
  (5.907904741, 199 modules) at ±0% in time, detector quiet for free. The pathology is not "no
  co-physical links" — it is the ~200-states-per-physical overlap regime.
- **The -N1 repair's whole cost on healthy networks is the fresh from-singletons discovery**
  (malaria `-C -N1`: 0.36 → 0.96 s for −1.20% bits, of which the cheap sources deliver ~nothing), and
  the trial's own regroup ESCALATION is a ready-made pathology signal. Final shape: at -N1 the repair
  runs fresh discovery only when the trial escalated (om5/om6), cheap sources otherwise. Measured:
  malaria/air30k -N1 back to old bits at old times; om5 -N1 6.868127 bits at 1.91 s (full repair, and
  ~25% faster than repair-everywhere because the fraction gate also trimmed its sub-arm set); the
  seeded `-c` -N1 rows return EXACTLY to pre-PR bits and times (the seed path has no from-scratch
  trial, so no escalation — and its optimizeFromSeed polish already ran the same operators).
- **1024-leaf floor → fraction-of-root gate** (sub-problem must hold ≥ 10% of the root's leaves; top
  level always eligible): scale-free, same measured outcomes on every row (om5's 24% super-group in,
  malaria's <1% modules out).

Residual constants and their justification: the 0.1%-of-L escalation threshold (pathology wins are
2–9%, healthy detector wins ~0.01% — two orders of separation on every measured network) and the
bestK < 64 direct escalation (fires only where the converged base is too coarse for the detector to
carry any signal; on the benchmark set that is om5's true collapse plus toy `-2` runs where the
blocks ladder costs microseconds).

**F42 third addendum — the om5 "collapse" was the one-level guard, not a snowball (2026-08-21).**
F42 described the two failure modes as "stalls fully fragmented (om6) or snowballs past every
community boundary into one module (om5)". The snowball half is WRONG, caught by Daniel asking what
critical difference could explain a phase shift between om=5 and om=6. Verified with `-vv` on the tip
binary: om5's `-2d -N1` trajectory ends FRAGMENTED at 8.108349273 bits, which is worse than the
network's one-module partition (7.989189332 bits — om6's is 7.993397315), so the #827 one-level
fallback fires ("columnar: worse codelength than one-level, putting all nodes in one module") and the
1-module output is the guard's, not the search's. Both networks fail the SAME way — stuck in the
fragment basin ~0.9–1.2 bits above the planted partition — and the om5/om6 difference is only whether
the trajectory's fragmented codelength lands above or below the one-module bound: om5 `-N10`'s better
fragmented trial (7.894 bits) stayed below it and was output as 996 modules. There is no evidence the
mem-aware aggregation ever coarsens past community boundaries on these networks; the correction's
role is the BARRIER (pairwise merges of community-pure fragments are uphill while the ~100-block
group merge is downhill), not a snowball. The regroup ladder's design is unaffected — it escapes the
fragment basin either way — but the mechanism record and the PR text needed this correction.

### F45 — Physical-partition seeding: scored, tried both ways, and why it is not the answer (2026-08-21)

Daniel's probe: could seeding with the physical network (every state in its physical node's module) replace
or complement the regroup ladder? Three measurements on the overlapping networks (PR #1029 binary):

- **The physical partition itself scores 9.988/9.992 bits** (om5/om6; 256 modules). It holds the MAXIMUM
  memory folding — the correction reaches −7.10 bits, against −4.54 at the planted partition and −0.67 at
  the fragments (om6 decomposition, from state flows + partitions) — but with zero co-physical links every
  bit of link flow crosses a module boundary, and the base terms explode. The planted optimum is the
  balance point: its −0.88 bits net win over the fragments = −3.87 bits of folding MINUS +2.99 bits of
  base cost. This is also the quantitative answer to "how much is the memory correction in this": the
  folding term is 4.4× the net win, fighting a base penalty of 3.4× the net win.
- **Soft `-c` from the physical partition FAILS both ways**: om5 `-2d -N1` → 7.989 bits (the one-level
  guard again) at 6.8 s, om6 → 7.882 bits at 5.1 s, om6 `-N10` → 7.858 bits at 54 s — worse in bits AND
  time than the free search with the ladder (6.87/6.88 bits at 1.8–1.9 s). Greedy single-state moves from
  the full fold surrender the folding gains one state at a time before any community forms — the same
  single-move barrier, approached from the opposite side.
- **As a pass-1 seed inside the normal pipeline** (throwaway COL_PHYSSEED: seedAssignment(physical) for
  the trial's first leaf move loop, then the ordinary aggregation): om6 lands at 6.8890 bits in 2.0 s
  WITHOUT the ladder — a real escape, 0.07% in bits above the ladder pipeline's 6.8840 — but om5 `-N1`
  still ends at the guard's 7.989 bits (its descent from the fold overshoots into the fragments), and the
  healthy control regresses: air30k `-2 -N10` 5.3931 → 5.4107 bits (+0.33%). So physical seeding is
  neither robust on the pathology (om5) nor safe on healthy networks; the biased start replaces the
  from-singletons discovery everywhere. Not shipped; binary kept as a session artifact only.

The single-state framing of F42's barrier is confirmed from both directions: from the fragments, one
co-physical move captures a ~1/50000 sliver of the −3.87-bit folding term while paying an immediate base
cut; from the full fold, one move pays an immediate folding loss before any base gain accrues. Only a
group move — ~100 flow-connected fragments containing ~10 states of each physical — crosses, and the
optimum folds each physical into ~20 module-level codewords, NOT one (that is the 9.99-bit physical
partition).

### F46 — The entropy-bias correction: nats vs bits, and which codewords are real (2026-08-24)

Follow-up to the two gaps the L\* reference turned up (a zero-exit module and disconnected components
being charged codewords that never occur). Both engines agreed with each other, so this was never a
parity bug; the question was what the correction should be. Master #1033, merged here.

**The counting model.** The network *is* the sample. In the stationary walk a link of weight `w` is
traversed `w` times in each direction per `2W` steps, so a walk of `D = Σ_α k_α = 2W` steps visits node
α exactly `k_α` times — the degrees. Every codebook is then a literal multinomial count vector:
twotriangles split in two gives module counts `(2,2,3 | 1)` with `n_1 = 8` and index counts `(1,1)` with
`n = 2`, and `L = Σ_c (n_c/D)·H(c)` reproduces the engine exactly (2.32073035683379 against the printed
2.320730357). Since `n_c = u_c·D` and the map equation weights codebook c by that same `u_c`, the usage
cancels: `E[L̂] − L = −Σ_c (K_c − 1)/(2 D ln2)` bits. Equivalently L is the entropy rate of the Markov
chain over codebooks and the ML bias is −(free parameters)/(2D) nats.

**Two things were wrong, one was not.**

1. *Units.* Miller–Madow's `(K−1)/(2n)` is in nats; the map equation is in bits. Verified on simulated
   multinomials (200k draws): at K=50, n=1000 the measured plug-in bias is −0.03589 bits against
   −(K−1)/(2n ln2) = −0.03535 and −(K−1)/(2n) = −0.02450.
2. *Impossible codewords.* A module holding the whole network can never be exited, in any flow model
   (recorded teleportation included: module exit is `α·p_i·(1 − t_i)` and `t_i = 1`), and its index
   codebook holds one codeword. twotriangles as one module: 5/(28 ln2), not 6/28 or 7/28.
3. *Not wrong: unobserved codewords.* The disconnected-component gap was reported as over-charging ~2×.
   It is only over-charging if the observed network is the whole population. Under the missing-links
   premise the option exists for, a node with no observed link and a module with no observed boundary
   link are unobserved, not impossible — and the measurement is one-sided. Fixed partition, 128-node
   planted graph, links removed at random, target 6.3749 bits: declared alphabet stays at 6.42 ± 0.04
   down to 5 % of links; an observed-count census (Miller–Madow's usual `N₀`) falls to 5.97.

**Why the flatness works, and why it pins the constant.** Under Bernoulli link retention `f` the bias to
return is `(1−f)(K−2)/(2 f D ln2)` while the correction supplies `(K−1)/(2 f D ln2)`; the difference is
f-independent to leading order and equals the value at `f = 1`. Predicted vs measured offset at f=1:
ring of 10 cliques 0.0855 vs 0.0855 bits, scale-free planted 0.1220 vs 0.1221 bits. Because both terms
scale as 1/f, only the right constant stays flat — measured max drift over 0 → 95 % removal:
`/(2D ln2)` 0.105 bits, `/(2W)` +0.474, `/(2D)` (nats) −0.189, uncorrected −0.852.

**Generalisation.** Hierarchical is exact: charging every codebook in the tree `childDegree − [no exit]`
reproduces the engine to 9 decimals on ninetriangles (38 parameters, D = 78) and on the weighted
unbalanced_hierarchy (51 parameters, D = 256.90 = sumWeightedDegree). Directed is only partial: the
correction removes half to two thirds of the drift, but flatness degrades as dangling nodes appear,
because unrecorded teleportation renormalises every flow by (1 − danglingRank) — the estimand itself
moves, which no entropy estimator can track. Measured at 95 % arc removal (87 of 128 nodes dangling):
plug-in −1.86 bits, corrected −0.90.

**Estimator survey (why Miller–Madow stays).** Screened against an O(1) move-loop delta and non-integer
flows: Grassberger needs integer counts (the `(−1)^{n_i}` term) — the same wall that sent
smiljanic2021incomplete to a Bayesian prior — and measured *less* flat than corrected MM; Chao–Shen /
Chao–Wang–Jost and shrinkage rise with removal; Krichevsky–Trofimov (MDL) rises monotonically; NSB needs
integration per codebook. MM is the only free one and the best fit here.

**What it does not do.** It cannot stop overpartitioning under link removal at any strength: at 90 %
removal the fragmented partition beats the planted one by ~2.4 bits of plug-in codelength while the whole
correction is ~0.06 bits, and strengths 1 → 8 walk the search from 49 to 14 modules with the Rand index
flat at ~0.76. That is the prior network's job (`--regularized`), not the estimator's.

#### F46 addendum — the hierarchical OO search under the correction (#1034)

Measuring the correction's own evidence rows turned up a second thing, pre-existing and not fixed here.
On a *hierarchical* OO run `--entropy-corrected` returns a partition far worse than one the same binary
scores. powergrid (4941 nodes, D = 13188): the corrected search gives **7.569248565** bits (37 modules,
2 levels), while the OO engine's own uncorrected 7-level partition (4.758729201 bits) scores
**5.086858089** under the same corrected objective. The correction on this network cannot exceed
0.33 bits — N + m − 1 over 2D ln2 — so a 2.48-bit gap is the search being steered by something other
than the reported objective, not a large correction.

Pre-existing: on the tip before the sync the same shape reads 6.961915684 against 4.986208728, a
1.98-bit gap; charging in bits scales every correction term by 1/ln2 and the gap with it. Two-level OO
is unaffected (5.924258027 corrected against 5.600443859 uncorrected — a partition that differs by about
the correction, as intended).

**The columnar engine does not show it.** `-C -N10 --entropy-corrected` returns 5 top modules over 5
levels at 5.073193845 — the uncorrected `-C` partition (4.741072) plus 0.33 bits — and lands within
0.014 bits of what the OO engine scores for its own uncorrected tree. Both engines agree on *scoring*;
only the OO hierarchical *search* diverges, which points at the level-wise correction each sub/super
instance carries with the whole network's node count (`setNetworkPropertiesFrom`) rather than with its
own codebooks, and at the `findHierarchicalSuperModules` comparison where that term does not cancel.
Filed as #1034 with the reproducer.

### F47 — Two independent defects in the #1029 regroup ladder: the gate's granularity, and the probe's teleport codebook (2026-08-25)

Three new networks in the same overlapping family (`networks/debug/Jelena/`, om2 / om4 / om8, joining
om5 / om6) each fail, and the two causes are unrelated. Both are in the ladder #1029 shipped; neither
was reachable from the om5 / om6 rows it was built on. Reference points for the whole family, all
`-C -2d`, seed 123 (planted `.clu` scored with `--no-infomap -c`, soft seed = the same file as `-c`):

| network | planted | one-level | free (tip) | soft-seeded | planted, `--regularized` | one-level, `--regularized` | free `--regularized` (tip) | soft-seeded `--regularized` |
|---|--:|--:|--:|--:|--:|--:|--:|--:|
| om2 | 6.789039995 | 7.970163568 | 6.739358212 | — | 7.583820576 | 7.970508085 | **7.939021094** | 7.532737480 |
| om4 | 6.880650147 | 7.982931800 | 6.861724654 | — | 7.584396786 | 7.982849200 | **7.973772049** | 7.547750556 |
| om5 | 6.902222527 | 7.989189332 | 6.868127142 | — | 7.791810113 | 7.989613065 | **7.967095701** | 7.735067968 |
| om6 | 6.930934993 | 7.993397315 | 6.884042436 | — | 8.025567656 | 7.993490371 | 7.981574549 | 7.961829587 |
| om8 | 6.981034760 | 7.994219601 | **7.412472853** | 6.875237392 | 8.294767960 | 7.994735672 | 7.978912396 | 7.994735672 |

The om column is the planted module count over four (om2 → 8 planted modules, om8 → 32), not the
overlap; states per physical grows with it too (110 → 229). Every row is zero-co-physical-link order-2
input, the F42 regime.

**Two rows in that table are not failures at all.** Under `--regularized` the planted partition of om6
and om8 is *worse than one-level* (8.026 / 8.295 against 7.993 / 7.995), and soft-seeding om8 from it
collapses to the one-level bound — so on those two the search's 7.982 / 7.979 is at or below the best
partition that exists, and the planted `.clu` is simply not the regularized objective's optimum. Only
om2 / om4 / om5 `--regularized` and om8 plain are search failures. Checking that before explaining
anything saved building a mechanism for a partition the objective does not want.

**Defect 1 — the ladder gates its candidate at BLOCK granularity against a LEAF-granularity
incumbent (om8, plain `-2d`).** A rung candidate is polished purify-only over the base units
(`m_noEmptyTargets`, F42's own choice — empty targets at block granularity re-fragment a coarse seed)
and then compared against `bestCodelength`, which belongs to a partition the leaf move loop has
already tuned. That is not a comparison between two partitions; it is a comparison between a
constrained one and a free one, and the ladder loses candidates to the handicap rather than to the
objective. On om8 the winning candidate reads 7.528429223 as blocks against the incumbent's
7.446619468 and is rejected; the detector then finds nothing, does not escalate, and the run ends in
the fragment basin. `COL_REGROUP=off` reproduces the tip's 7.412472853 bit-for-bit — the arm was
completely inert on om8. Given the same leaf-level tune the incumbent had, the same candidate reads
**7.075193632**, the detector escalates at 4.99%, and the run ends at **6.893377041 with 911 modules**
(−7.00% in bits; seeds 234 / 345 give −6.5% / −7.0%). Note the target scale: om8's optimum is ~900
modules, not the planted 32 — the soft-seeded 6.875237392 also has 894 — so this is not the om5/om6
"merge ~100 blocks into one community" barrier at a different size, it is the same gate being wrong
about a 4.7× coarsening.

**Defect 2 — the probe's enter-flow transform rescales flow but not the teleport aggregates (every
`--regularized` row).** The probe clusters the block graph under `probeNet.flow = probeNet.enter`,
which rescales each unit's codeword usage from its flow to its boundary flow. The per-unit teleport
aggregates were left at the original network's scale. **The inconsistency is the defect, not the
teleport term itself** — the teleport codebook keeps its full magnitude while everything it competes
with shrinks to boundary flow. With recorded teleportation it then dominates outright: on om2 the
global teleport flow is ~2x the summed enter flow, and a module's teleport enter/exit is
size-proportional and community-blind, so the probe minimizes mostly a uniform size penalty. It
collapses to 100 groups where the consistent probe resolves 536. A no-op without recorded
teleportation, hence bit-identical on every base and plain-memory row by construction.

**Which correction: rescale, not zero.** The first fix tried was zeroing the aggregates (`drop`) — the
probe as a pure structural detector. Rescaling them by the same factor the transform applied to flow
(`scale`) matches the diagnosis instead of routing around it, and it measured better on BOTH axes. At
`-N10`, seed 123, min of 3, `old` = tip:

| row | old bits | drop bits | scale bits | old t | drop t | scale t |
|---|--:|--:|--:|--:|--:|--:|
| om2 | 7.936999705 | 7.549114839 | **7.547672349** | 2.615 s | 3.116 s (+19.2%) | **2.751 s (+5.2%)** |
| om4 | 7.973076681 | 7.556018667 | 7.557398694 | 7.197 s | 6.833 s (-5.1%) | **5.750 s (-20.1%)** |
| om5 | 7.967531078 | = | = | 5.986 s | 7.695 s (+28.6%) | **6.619 s (+10.6%)** |
| om6 | 7.981574549 | = | = | 5.697 s | 7.425 s (+30.3%) | **6.497 s (+14.0%)** |
| om8 | 7.976140205 | = | 7.977209567 (+0.013%) | 8.352 s | 9.488 s (+13.6%) | **6.247 s (-25.2%)** |

`scale` wins every time cell against `drop` and is equal or better in bits on three of five rows;
om8's +0.013% in bits comes with -25.2% in time against the tip. `drop` is kept as the A/B handle. The
residual against the tip is om6 **+14.0%** and om5 **+10.6%** in time at unchanged bits — the price of
the om2/om4 wins in the same regime, because the ladder now walks a real community hierarchy on these
networks instead of a collapsed one, and walks more rungs doing it. A within-family trade
(-4.89%/-5.21% in bits on two rows against +10..14% in time on two others), reported rather than
hidden.

**The two fixes only work together, which is why neither shows up alone.** Same binary, env-gated:

| network | tip | probe fix only | leaf-tune fix only | both | soft-seeded |
|---|--:|--:|--:|--:|--:|
| om2 `-2d --regularized` | 7.939021094 | 7.939021094 | 7.930556214 | **7.550748053** | 7.532737480 |
| om4 `-2d --regularized` | 7.973772049 | 7.973772049 | 7.973772049 | **7.557135560** | 7.547750556 |
| om8 `-2d` | 7.412472853 | — | 6.893377041 | **6.893377041** | 6.875237392 |

The probe fix finds the right grouping and only the leaf tune can see that it is right (the probe-fix
columns use the shipped `scale` correction; `-N1`, seed 123). om2 / om4 `--regularized` both end
*below* the planted partition (7.551 / 7.557 against 7.584 / 7.584).

**Shape, and what each constraint bought.** Three shapes were measured before the final one.
(a) Leaf-tune every rung: om8 fixed, but om4 / om5 plain drift +0.003% / +0.007% in bits — the ladder
reaches a better intermediate (om5's rung goes 7.481 → 7.176) and greedy path dependence hands back a
hair at the end — for +21.7% / +10.2% in wall. (b) Leaf-tune every REJECTED rung: om2 / om4 / om5 / om6
plain bit-identical, om8 fixed, but ~4 tunes per ladder. (c) FINAL: leaf-tune the first rung only, and
only when the cheap score does not already win, capped at ONE sweep. Rung 0 is the only rung whose
candidate is a grouping of the units the incumbent is itself made of; restricting to it reproduced every
improved row exactly while cutting a third of the arm's CPU, and at rung 0 the "ladder still
empty-handed" guard is redundant, so the condition is one clause instead of two. The cap is on the
TEST, not on the answer — an accepted candidate is re-tuned to convergence by the downstream fine-tune
regardless, so one sweep only has to establish that the candidate wins. One sweep reproduces the
uncapped outcome on om8 exactly and on om2 / om4 `--regularized` within 0.003% in bits, and makes the
test conservative: a candidate needing more than one sweep is not accepted.

**Result: 6 rows better, nothing worse, 22 bit-identical** (interleaved against a clean build of the
tip a008b85c, md5 45d8f427c293fa9f0a4b8e3e64eecb61; new md5 74138caa8a9dfbecabf5798f84a2579e). Better:
om8 `-2d` −7.00%, om4 `-2d --regularized` −5.21%, om2 `-2d --regularized` −4.94%, air30k
`-2d --regularized` −0.072%, air30k `-d --regularized` −0.026%, om5 `-2d --regularized` −0.0096% — all
in bits. Bit-identical: om2 / om4 / om5 / om6 plain, om6 / om8 `--regularized`, air30k `-C` / `-2` /
meta / `-N1`, malaria `-N10` / `-N1`, multilayer, lazega, wikispeedia `-2d` / `-d`, powergrid,
science2001, politicalblogs, jazz, ninetriangles, pref-25.

**The leaf tune's cost on the overlapping family is irreducible at the gate — measured, not argued.**
On om8 `-C -d -N10`, a bit-identical row, the tune fires 10 times and every one is wasted: +9.8% in
time for 0 change in bits (min of 5, tip 8.868 s → 9.733 s; with `COL_REGROUP_LEAFTUNE=off` it is
8.713 s, so the whole cost is the tune and the probe fix is free there, as it must be without recorded
teleportation). The obvious shaping is a distance gate — only test a candidate whose block-granularity
score is close to the incumbent — and the distribution kills it. Those 10 wasted tunes sit at gaps of
1.12, 1.14, 1.20, 1.31, 1.32, 3.99, 4.08, 4.10, 4.33 and 4.60% above the incumbent, and **the rescue
that is worth −7.00% in bits sits at 1.0986%** — inside the cluster, below five of the wasted ones. A
threshold that keeps the rescue keeps half the waste; one that removes the waste removes the rescue.
Earlier evidence agrees from the other side: air30k's useless test is at 0.82%, *closer* than om8's
rescue. So no gate available at that point separates them, and the cost is reported rather than tuned
away with a constant that has one rescue as its evidence.

**Cost, measured by the operator's own clock rather than by wall.** The session's machine sat at load
9.8–16.5 (a video call plus an editor re-indexing), which put ±5–10% on every sub-5% wall delta and
produced an inversion that gave the game away: malaria read +7.7% with a 1-sweep cap and +3.0% with a
2-sweep cap, when 2 sweeps strictly do more work. So the arm was clocked directly: **10 capped leaf
sweeps per `-N10` run, 1.3–2.5% of engine CPU** on air30k `-C` / `-2` / meta, wikispeedia and malaria,
every one of them bit-identical in bits. That figure is for the HEALTHY rows only — on the overlapping
family the same tune reaches ~10% (above), because there each sweep is over 50-58k leaves and the
hierarchical build runs a ladder in every qualifying sub-optimizer. The earlier "+16.6% on air30kmeta" was the loaded machine,
not the arm — the arm is 0.16 s of a 12 s run. A leaf sweep has no cheaper form, and no pre-filter
separates the rescue from the doomed tests: om8's winning candidate sits 1.10% above the incumbent at
block granularity and air30k's useless one 0.82%.

**Open: om5 `-2d --regularized`** stays at 7.966331368 against a soft-seeded 7.735067968 — 3.0% in
bits, the one row in the family neither fix reaches. It is a third mechanism, not a remainder of these
two: om2 and om4 came apart only because both defects happened to compose, and there is no evidence
yet that om5 is one more of the same kind.

**Not in scope, by decision: the object-oriented engine.** The whole family fails there, including the
om5 / om6 rows #1029 is credited with — OO `-d2` gives om5 one module at 7.989189332 and om6 3364
modules at 7.803592696, and OO `-d2 --regularized` collapses all five to one module. The regroup ladder
is columnar-only and its OO counterpart, `coarseTune`'s super-network, is the Louvain equivalence F42
already killed as dead hypothesis 2, so there is no probe there to fix. Daniel's call: this closes when
columnar replaces OO, not before, and no separate issue is filed for it.

### F48 — Absolute wall time is not comparable across sessions on this machine; instructions retired is (2026-08-25)

Daniel spotted that web-NotreDame `-C -N10` reads 18.6 s in the #1035 snapshot and 20.0 s in this PR's,
for what should be the same binary, and asked whether the comparison was even like-for-like. It was —
and the number still does not come back, which is the finding.

**The comparison is apples-to-apples, checked rather than assumed.** Same binary (md5
`45d8f427c293fa9f0a4b8e3e64eecb61`, logged on the `sync-1033` arm of `sync1033-fullrefresh`), same
flags, same instrument (that batch's own note says "engine total_s, min of 3 interleaved reps"), same
codelength (5.5685292931). Rebuilding from the commit is a no-op: the build is reproducible and the
md5 already matches.

**It is not load, and there is no clock headroom.** At load 2.2, five reps of that binary give
instructions 182.44-182.59e9 (±0.09%), cycles 61.73-62.32e9, **3.174-3.200 GHz on an M1 Max whose
P-core ceiling is 3.228 GHz**, IPC 2.93-2.96, and `timing.total_s` min **19.26 s** — still +3.8% over
the logged 18.5602 s. `/usr/bin/time -l` shows 19.57 s user against 20.57 s wall, so the process is not
being starved of CPU (95%); it is executing at ~4% worse IPC for an identical instruction stream. With
the clock already at the ceiling there is nowhere for the missing 4% to come from except the memory
subsystem (57 days uptime, 29.2M pageouts).

**And it is not a uniform slowdown, so no correction factor exists.** Same binary, same instrument,
load 2.2, against the `sync1033-fullrefresh` log:

| row | logged | now (min of 5) | delta |
|---|--:|--:|--:|
| powergrid `-C -2 -N10` | 0.1115 s | 0.0965 s | **-13.5%** |
| powergrid `-C -N10` | 0.2425 s | 0.2356 s | **-2.9%** |
| web-NotreDame `-C -d -N10` | 18.5602 s | 19.26 s | +3.8% |
| science2001 `-C -d -N10` | 2.8900 s | 3.0143 s | +4.3% |
| malaria `-C -N10` | 2.9570 s | 3.1397 s | +6.2% |
| air30k `-C -N10` | 3.5960 s | 3.9181 s | +9.0% |

Small cache-resident rows come out FASTER than logged, large / memory-heavy ones slower, spanning
-13.5% to +9.0%. A session-to-session scaling factor would have to be one number; it is not one number.

**What to do about it.** Absolute wall from a previous PR's snapshot is not a baseline — only a paired
old-vs-new delta measured inside one session is, which is what the comparison tables already report and
why the conclusions here are unaffected. For the cross-session question, use **instructions retired**
(`/usr/bin/time -l`), which is load-, clock- and session-independent:

| row | old instructions | new instructions | delta |
|---|--:|--:|--:|
| web-NotreDame `-C -d -N10` | 182 430 839 766 | 182 461 445 558 | **+0.017%** |
| om8 `-C -2d -N1` | 7 076 040 605 | 21 985 221 575 | +211% |
| om6 `-C -2d --regularized -N10` | 36 568 382 061 | 42 478 160 771 | +16.2% |

web-NotreDame settles the original question outright: this PR issues 0.017% more instructions there, so
the 18.6 -> 20.0 s gap contains nothing of this change. It also cross-checks the costs that ARE real —
om6's +16.2% in instructions against the +14.6% in wall measured separately at min-of-5. The snapshot
now carries an instructions column for exactly this reason, at no extra measurement cost (one
`/usr/bin/time -l` execution yields both).

**F48 addendum — the central claim above is WRONG; the burst was the artefact (2026-08-26).** Daniel
pushed twice on the web-NotreDame number and was right both times. Re-measured with the min taken over
**5 reps spread across a ~55-minute interleaved batch** at load median 3.5 (max 7.3), the tip binary
gives web-NotreDame `-C -N10` **18.66 s against the logged 18.5602 s (+0.5%)** and `-C -2 -N10`
**17.21 s against 17.1925 s (+0.1%)**. It reproduces.

What went wrong in the measurement above: those five reps ran **back-to-back inside a single ~2-minute
window** while Mail.app was indexing at 167% CPU. Min-of-5 over a burst samples ONE machine moment five
times; min-of-5 spread across a long batch samples five different moments and actually finds the floor.
The 1-minute load average looked fine (4.0-5.1) throughout, which is exactly why it was not caught —
`uptime` did not see a single busy process saturating memory bandwidth.

Across the 60 configurations shared with `sync1033-fullrefresh` on the same binary, the corrected batch
reproduces the log to **within +2.6% / -8.1% for every row above ~0.1 s** (median -3.2%; the large
negatives are all sub-10-ms rows where min-of-5 simply beats min-of-3 by microseconds). So **absolute
wall IS comparable across sessions on this machine to a few percent**, and the earlier "no correction
factor exists" conclusion was an artefact of the burst, not a property of the machine. The rule to
carry forward is about the *sampling*, not the comparability: **never take min-of-N as a burst — spread
the reps across the batch**, which the interleaved old/new harness does for free.

The instructions-retired part of F48 stands and is worth keeping: it is load- and clock-independent,
costs nothing (`/usr/bin/time -l` yields it alongside the wall on the same execution), and it is what
separated real work from noise on rows where the two disagree — science2001 `-C -F -N10` read +4.9% in
wall at **+0.01% in instructions** (noise), while om6 `-C -2d --regularized -N10` read +10.0% in wall
at **+16.1% in instructions** (real). Across the 99 bit-identical configurations the median instruction
delta is **+0.079%**, which is the cleanest available statement that the change is inert where it
should be.

**A second thing this turned up: the #1035 snapshot's overlapping rows contradict the run log itself.**
For om5 `-C -2d -N10` the log holds the SAME binary md5 `50ef742d84a04dfff2471ba5e895c676` twice with
two different codelengths — **6.8666178047 (top 308)** in `pr1029-final` / `pr1029-fullrefresh`, and
**7.1087323962 (top 130)** in `sync1033-fullrefresh`. A deterministic binary cannot do both on the same
input, and today every build reproduces 6.866617805 (top 308): OPENMP=0 and OPENMP=1 alike, with
`COL_REGROUP=off` / `COL_HSPLIT_WINNER=off` / `COL_PARTSEED_Q=1` all failing to produce 7.1087 either
(they give 7.89383431 / 6.866617805 / 6.866617805). The `-c` seeded row rules the input out: sync1033
logged om5 `-2d -c -N1` = 6.8577781131 and it reproduces exactly today, so the `.net` and `.clu` are
unchanged. So the sync1033 overlapping rows were not produced by the binary their md5 claims — the
md5 column is written from a hardcoded table by the logging script, i.e. an assertion, not a
measurement. No cause is offered beyond that; the numbers in this PR are freshly measured and agree
with the pr1029 batches.

**F47 addendum — defect 2 was mis-stated and is pulled out of the PR; the gate got a real scope (2026-08-26).**

Daniel rejected the `scale` correction as a hack and told me to derive the answer from the map equation
rather than from the enter-flow transform, which is an implementation detail. He was right on both
counts, and the derivation lands somewhere neither `keep`, `drop` nor `scale` was.

**What the map equation says.** A module's use rate of the index codebook is its ENTER rate. Under
recorded teleportation the walker enters a module either across a link or by teleporting into it from
outside, so

    q_m = e_m + (T - t_m) * w_m

That is not a new formula: it is exactly what `moduleTeleEnter` computes and what every scoring site in
the columnar core adds to the link-only `m_mEnter` (initPartition, the move loop, the merge operator,
`hierarchicalCodelengthFromStack`). **Scoring was always correct.** What was wrong is that two places in
the OPTIMIZER feed themselves `Level::enter`, which carries only `e`: the regroup probe, and the
hierarchical up-build in `buildHierarchyFromBottom` (both `superNet.flow = cur.enter` and the
`curIndexCodelength` sum next to it). So the objective has always been `q` while the search proposes
against `e` whenever teleportation is recorded. My earlier framing — "the transform rescales flow but
not the teleport aggregates" — described the symptom; the cause is simply the wrong enter.

**Verified that scoring is a separate code path and does not move**: a multi-level tree round trip on
air30k `-d --regularized` gives **8.993069309** on OO, on the columnar tip, and on the corrected binary
alike, and the planted `.clu` gives 7.791810113 on all three. Twelve fixed-partition configurations
across om2/om5/om6/om8, with and without `--regularized`, are identical on all three arms.

**Filed as #1038, with the evidence Daniel asked for.** Instrumenting `buildHierarchyFromBottom` to
print its own `curIndexCodelength` beside the map equation's value for the SAME level shows the
optimizer steering by a number that is 43.7% wrong on om5 (4.371369072 against 6.283373261) and 72.0%
wrong on om8 (3.673964956 against 6.317956021), against +0.04% on air30k — the error tracks how much of
the flow teleports, and on the overlapping networks the optimizer is blind to 41% of the index rate it
is minimising. Note what did NOT work as evidence: round-tripping the engine's own output through
`--no-infomap -c` mismatches by ~8 bits on `-C -2` too, i.e. with no teleportation at all, so that is a
separate output/read-back problem and cannot be used here (the written `.clu` for air30k has 2646 rows
for a 13213-state, 183-physical network).

**Not shipped here, and it is COLUMNAR-ONLY.** Daniel's call: the correction is too large for this PR
and needs its own. It does NOT need a master counterpart, which corrects what I first told him — the OO
core folds the teleport term straight into the node's enter flow in `aggregateFlowValuesFromLeafToRoot`:

    node.data.enterFlow += (m_root.data.teleportFlow - node.data.teleportFlow) * node.data.teleportWeight;
    node.data.exitFlow  += node.data.teleportFlow * (1.0 - node.data.teleportWeight);

so in OO `enterFlow` IS q, there is no link-only enter to pick up by mistake, and every consumer of it —
including the super-network build — is correct by construction. The columnar core keeps the two apart on
purpose, because a group's (T - t_G)w_G is not additive over its members and must be recomputed from the
aggregates at each level; the price of that representation is exactly this bug class, a consumer of
`Level::enter` that forgets to add the teleport term. Worth remembering as a hazard of the split, not
just as one defect. Consequences of pulling it, measured:

- The corrected index rate ALONE buys nothing and costs time — om2 `-2d --regularized -N1` and om4 stay
  bit-identical at +32% / +21% in seconds, om6 `-2d --regularized -N10` +25%. It makes the probe resolve
  finer, better proposals which the block-granularity gate then rejects anyway.
- So the om2 / om4 `--regularized` wins (-4.89% / -5.21% in bits) belong to that PR, not this one.
  **This PR now fixes om8 plain only.**

**The gate got its scope from the escalation signal, which is Daniel's "spend the effort where it is
really needed".** The leaf-granularity test answers an escalation question, so: it runs unconditionally
in the DETECTOR pass, and is carried into the escalated ladder only when the detector's own accepted
rung came from it. A trial that escalated on the block score alone is one where the ladder already
works. Measured in instructions retired (min of 3 for `-N1`, one run for `-N10`):

| row | before the gate | with the gate |
|---|--:|--:|
| om5 `-2d --regularized -N10` | +13.8% | **-0.02%** |
| om6 `-2d --regularized -N10` | +16.1% | **+0.01%** |
| om8 `-2d --regularized -N1` | +61.4% | **+0.07%** |
| om2 / om5 / om6 `-2d -N1` | +4.5..4.8% | **+0.003..+0.065%** |
| om8 `-2d -N1` (the fix) | +210% | +210% (kept) |
| om8 `-2d -N10` (the fix) | -2.4% | -2.4% (kept) |

Two variants were measured and rejected. **Detector-only** loses the om8 fix entirely (back to
7.412472853) while still spending +18.7% in instructions — the escalated ladder's rung-0 test is
load-bearing. **Root-optimizer-only** changes no measured row at all, so it is an unjustified constant
and was removed rather than kept "just in case".

**The one row that still pays: om8 `-C -d -N10`, +9.2% in instructions at unchanged bits.** There the
root detector's test genuinely wins, so the escalation gate correctly lets it through, but the
hierarchical pipeline does not convert the escape into a better answer — both arms end at 6.987473156,
which is itself worse than what the two-level search now reaches on the same network (6.887234466).
That gap between `-d` and `-2d` on om8 is present in BOTH arms and is not created here; it looks like a
separate up-build limitation and is left as an open observation rather than folded into this change.

**F48 second addendum — min-of-N wall does not resolve 2% on this machine, at any N (2026-08-26).**

Daniel: the snapshot showed web-NotreDame `-C -N10` at 18.7 s old and 18.2 s new — a -2.4% "win" on a
row where the codelength is identical — and asked which number is right. Both are, and that is the
problem. The five reps behind them, same session, load 2.8-6.8:

| rep | old | new |
|---|--:|--:|
| 1 | 19.557 | 19.839 |
| 2 | 19.895 | 18.922 |
| 3 | 19.505 | 19.465 |
| 4 | 19.302 | 19.376 |
| 5 | **18.660** | **18.216** |

Both minima come from rep 5 and the arms overlap completely in reps 1-4. The WITHIN-arm spread is
18.66-19.90 = 6.6%, three times the 2.4% "difference" between arms, so min-of-N is just latching onto
whichever arm caught the luckiest sample; more reps cannot fix that, they only give the luck more
chances. Instructions retired for the same pair differ by **-0.042%**, which is the true answer: the
code does the same work there, as it must, since the ladder cannot even run on a base network.

Consequences for the protocol, which is now what Daniel asked for rather than what I had:
- **Instructions retired is the comparison**; wall is context. Any wall delta under a couple of percent
  on a row whose instructions moved <0.1% is noise and must not be reported as a result.
- **One run per `-N10` row** is enough — the deterministic codelength plus the instruction count carry
  the comparison — and **interleaved min-of-3 for `-N1` rows**. That is ~12 minutes for the full set
  instead of the 55 the min-of-5 sweep took.
- The earlier claim that min-of-3 was insufficient was never demonstrated; what was demonstrated was
  burst-versus-spread, and folding the two together was wrong.

### F49 — The index rate q at every enter-flow transform (#1038), and the leaf-tune restriction that was hiding a 5% win (2026-08-26)

Two changes, measured together and separately. The first is the correctness fix #1038 asks for; the
second is the one that makes it pay, and it was found by trying to reproduce #1038's own claimed
numbers and failing.

**The derivation, and OO as the independent witness.** A unit's index-codebook use rate is the rate at
which a walker enters it, across a link OR by teleporting into it from outside: `q = e + (T − t)·w`.
`ColumnarLevel::enter` carries only `e`; every *scoring* site adds the teleport term itself, which is
why scoring was always right. Six *optimizer* sites read `Level::enter` as a node flow and never added
it — the regroup probe, `buildHierarchyFromBottom`'s `superNet` and its `curIndexCodelength`,
`refineLayerWithinGrandparent` and `subClusterLevel`'s `interior ? base.enter[g] : base.flow[g]`,
`refineTopLayer`, and `splitLevelModules`' move base (dead by default; COL_HSPLIT is off). All six now
go through one `setIndexRateAsFlow` / `unitIndexRate` pair.

The decisive check is not the algebra, it is OO: `InfomapBase::transformNodeFlowToEnterFlow` sets
`module.data.flow = module.data.enterFlow`, and `aggregateFlowValuesFromLeafToRoot` has *already*
folded `(T − t)·w` into every non-leaf `enterFlow` (`if (!node.isLeaf())` — leaves are untouched, so
the columnar leaf level's `enter` is genuinely link-only and there is no double count). OO's
super-network node flow **is** `q` and its super-level gate compares against an `oldIndexLength` built
from the same quantity. This was an OO-parity regression, not a new heuristic — which is a much
stronger justification than the measurement, and it is the reason to ship a change that on its own
buys almost nothing.

**F47's defect-2 numbers do not belong to this fix.** F47 records om2 / om4 `-2d --regularized` at
−4.89% / −5.21% in bits for the probe fix combined with the leaf-granularity gate. On the merged tip
none of that reproduces: the correct `q` leaves both rows bit-identical, and so does the rejected
`scale`, and so does `drop`. Establishing that before explaining it (the F45 discipline) is what found
the real cause — the numbers were measured with an **unrestricted** leaf-granularity test, and #1037
shipped the escalation-source restriction (`tuneWonInDetector`) afterwards, which silently took them
back. The PR that fixed om8 undid the om2 / om4 rescue in the same commit and neither snapshot noticed,
because the shipped snapshot only claimed the two om8 rows.

**The two changes are each necessary and only jointly sufficient**, one build, `--seed 123 -N1`:

| | om2 | om4 | om5 | om6 | om8 |
|---|--:|--:|--:|--:|--:|
| tip 60378779 | 7.939021094 | 7.973772049 | 7.967095701 | 7.981574549 | 7.978912396 |
| index rate q only | = | = | 7.966672583 | = | = |
| leaf-tune scope only | 7.930556214 | = | 7.968281689 | = | 7.978296239 |
| **both** | **7.548816177** | **7.556894677** | 7.966995214 | = | = |
| rejected `scale` + scope | 7.550748053 | 7.557135560 | 7.966083701 | = | 7.976260398 |
| soft-seeded | 7.532737480 | 7.547750556 | 7.735067968 | 7.961829587 | 7.994735672 |
| planted | 7.583820576 | 7.584396786 | 7.791810113 | 8.025567656 | 8.294767960 |

om2 and om4 end **below their planted partitions**. And the derived `q` matches the rejected `scale`
hack to within 0.03% in bits on the two rows that move — so the hack bought nothing the derivation does
not, which is the cleanest possible vindication of being made to derive it.

**Cost, and the part of it that is waste.** Instructions retired, same build, against the tip:

| row | q only | q + scope | bits |
|---|--:|--:|---|
| om2 `-2d --regularized` | +28.80% | +37.30% | **−4.92%** |
| om4 `-2d --regularized` | +23.65% | **−26.25%** | **−5.23%** |
| om5 `-2d --regularized` | −12.44% | −9.34% | −0.001% |
| om6 / om8 `-2d --regularized` | +29.75% / +31.62% | +34.88% / +37.81% | = |
| om2 / om4 / om5 / om6 / om8 `-d --regularized` | +89…+149% | +89…+149% | = |
| air30k `-d --regularized` `-N1` / `-N10` | +0.47% / +0.27% | +6.11% / +1.60% | +0.027% / −0.027% |
| om2 `-2d` plain | −0.65% | +3.76% | = |
| air30k / malaria / science2001 / wikispeedia plain | ±0.3% | ±0.3% | = |

The `-d --regularized` rows are the ugly cell: om8 goes 4.67G → 11.61G instructions for a
bit-identical answer. It is *correct* work — with the fair gate the up-build keeps a super-level the
broken gate discarded, 3 levels instead of 2 — and it is then thrown away in full, because on this
family the regularized objective's optimum is the one-module partition and the one-level guard
collapses the stack (om8: the build reaches 9.008 against a 7.995 one-level bound, the tip reached
9.018). A **sound** early exit exists — every deeper stack is bounded below by `stackL − indexTerm(k)`,
by induction on `total(k+1) = total(k) − indexTerm(k) + superCodelength` with `superCodelength ≥
indexTerm(k+1) ≥ 0` — but it is far too loose to fire here: om8 gives 9.018 − 4.873 = 4.145 against
7.995. Anything tighter is a heuristic and belongs to its own change. Filed as part of #1041.

**What the restriction actually bought.** ~4% of instructions on a handful of rows — and om4
`-2d --regularized` is 26% *cheaper* without it, because the run stops thrashing a basin it cannot
leave. Every plain row is bit-identical with the restriction removed, om8's 6.893377041 included. It
was the wrong trade and the A/B handle (`COL_REGROUP_LEAFTUNE_SCOPE=detector`) is kept only so the old
behaviour stays reachable.

**Both open observations from F47 were tested; both are real and both are now issues.**

- **om5 `-2d --regularized` is a third mechanism (#1042).** Neither fix touches it: 7.966672583 under
  one, 7.966995214 under the other, against a soft-seeded 7.735067968 — 3.0% in bits, and only 0.28%
  below the one-level bound. Also settled here: om6 and om8 are not failures on that row at all, since
  their planted partition scores *worse* than one-level under `--regularized`, so om5 is the last real
  regularized failure in the family.
- **The om8 `-d` observation is family-wide and much larger than recorded (#1041).** `-C -d` is 4–14%
  worse in bits than `-C -2d` on all five, and on om2 / om4 / om5 / om6 the tree it builds is so much
  worse than one-level that the guard collapses it to a single module (om4 free `-C -d` returns
  *exactly* its one-level 7.982931800, from a 4-level build at 8.326725668). Seeding the hierarchical
  run with the two-level answer reaches it or better every time — and on om8 reaches **6.717989927**,
  2.54% in bits BELOW the two-level optimum, so the hierarchy is real and the up-build simply never
  enters its basin.

**F47 addendum correction — the "round-trip mismatch" was me feeding back the wrong file (#1039).**
F47's addendum recorded the engine's own output failing to re-score, ~8 bits out on air30k even
unregularized, and 2646 rows written for a 13213-state network. Both observations were right and the
conclusion was wrong. A higher-order run writes two cluster files; the **physical** `air30k.clu` has one
row per *(physical node, module)* pair — 2646 rows over 183 distinct ids, one node in 60 modules — and
is not a partition of the state network at all. Fed back it gives 13.44800187; the **state-level**
`air30k_states.clu` and `_states.tree` both round-trip **exactly** (5.393492268, and 5.396864731 on
OO). OO returns the same wrong 13.44800187 from the physical file, so what is real here is a shared
reader defect: `-c` accepts a cluster file with 2463 duplicate ids and silently keeps the last of each,
with no warning at any verbosity.

**F49 sweep result.** 121 paired configurations, **110 bit-identical** at a median +0.040% in
instructions (+0.92% in time). Ten rows better in bits: om4 `-2d --regularized` −5.23% / −5.22%
(`-N1` / `-N10`), om4 `-d --regularized -N10` −5.22%, om2 `-2d --regularized` −4.92% / −4.89%,
om2 `-d --regularized -N10` −4.84%, air30k (reg.) `-C -2 -N10` −0.072% and `-C -N10` −0.027%, om8
`-d --regularized -N10` −0.014%, om5 `-2d --regularized -N1` −0.001%. One row worse: air30k (reg.)
`-C -N1` +0.027% in bits for +6.28% in instructions — single-trial path dependence inside a much
larger pre-existing gap (OO 5.591403536 against the columnar 5.668390329 on that row), and the same
network moves the other way at `-N10`. Twelve bit-identical rows pay 34–148% more instructions, all
of them om `--regularized`; the `-d --regularized` block is the up-build waste analysed above.

The sweep ran with an unrelated job holding ~5 of 10 cores (46% idle), so absolute times sit ~10–15%
above the previous snapshot's on identical code (web-NotreDame `-C -N10` 21.1s against 19.4s, instr
−0.08%). The arms are interleaved so the deltas survive, but several time deltas are visibly noise
against their instruction counts — web-NotreDame `-C -2 -N10` reads −11.9% in time at −0.24% in
instructions. That is the F48 lesson applied rather than rediscovered: where the two disagree, the
instruction count is the measurement.

> **Renumbered on merge (2026-09-05).** These two findings were written before
> [#1043](https://github.com/mapequation/infomap/pull/1043) landed and were still uncommitted when it
> did; that PR had already taken F49. They are F50 and F51 here, unchanged otherwise.
**F49 addendum — the leaf level's `enter` was never link-only under recorded teleportation (2026-10-13,
F68).** F49 reasoned that "leaves are untouched, so the columnar leaf level's `enter` is genuinely
link-only and there is no double count", because `aggregateFlowValuesFromLeafToRoot` folds `(T − t)·w`
into non-leaf nodes only. That checked the wrong producer. A leaf's own enter/exit come from
FlowCalculator, which has stored them as total rates since the regularized map equation (#181): the
regularized fallback sets `enterFlow = flow − t·w − self-link`, and the directed branch adds `t·(1 − w)`
and `(T − t)·w` when teleportation is recorded. Both columnar leaf builders copied those totals into
`linkEnter` / `linkExit`, so every module rate the move loop and the aggregation passes formed counted
each member's teleportation twice. F49's index-rate change stands; its premise about the leaf level does
not. See F68.

### F50 — First-order fallback for dangling state nodes: the model change is real but only pays on om2 (2026-08-26)

Daniel's observation: the overlapping networks have a high rate of dangling state nodes, so ~1/8 of the
flow teleports globally each step and a second-order walk collapses to **0th** order. Proposal: patch a
dangling state node `(a,b)` with links to the states `(b,x)`, preferring those that have out-links, so
the walk falls back to **first** order instead. Investigated by generating the patched networks in
python and running the existing binary (v2.15.1, md5 `82624b207d96b1c391d3c6237af8ca1a`) on both arms —
no C++ written.

**The dangling rate and the dangling flow are both as claimed.** `-2d`, unrecorded teleportation:
om2 14.8% of states / **13.15% of flow**, om4 10.0%, om5 12.1%, om6 13.9%, om8 15.9% / **14.24% of
flow**; wikispeedia 8.9% / 2.25%; air30k 4.5%.

**The trigram formulation is not implementable as stated, but an exact structural equivalent is.**
Infomap has no path/ngram input format — input is always a network, and `StateNetwork::StateNode` holds
`id`/`physicalId`/`name` with **no memory field**. The memory only exists in the state *name*
(`{169}_80`, `A -> B`), which is no basis for a core feature. It does not need to: in a consistent
order-2 state network, **every in-neighbour of `t` sits at `t`'s memory node**, so

> `t` is a first-order continuation of physical node `b`  ⟺  `t` is the target of an out-link of some
> state node at `b`,

with weight = the aggregated out-distribution `q_b` of the physical node. Checked against the
name-encoded memory: **precision exactly 1.000** (0 of 49 440 om2 links and 0 of 23 411 wikispeedia
links have a target whose name-memory differs from the source's physical node), and every dangling node
gets a non-empty candidate set on all five networks. It captures 100% of the *observed* `b→x`
transition mass; set-recall against the name-derived `(b,x)` sets is 0.83–0.97, the gap being
path-initial states `(b,x)` that were never arrived at and so have no in-link. **No fallback tier is
needed** — the "if there are none, jump on a trigram in the middle" branch never fires.

**The tier preference is not a refinement, it is the whole result — it flips the sign.** om2, seed 123:

| om2 variant | ×links | time (s) | modules (8 planted) | AMI vs planted |
|---|--:|--:|--:|--:|
| base | 1.00 | 7.1–11.1 | 638 | 0.7303 |
| memoryless-hub state per phys node | 1.48 | 15.1 | 420 | 0.3238 |
| tier-1, top-8 | 1.68 | 9.7 | 1915 | 0.1932 |
| tier-1, top-32 | 3.70 | 15.4 | 267 | 0.7913 |
| **tier-1 (targets with out-links)** | 7.73 | 49.8 | 182 | **0.8379** |
| all continuations `(b,x)` | 9.14 | 38.4 | 186 | 0.6540 |

Linking to *all* `(b,x)` is **worse than not patching at all** (0.654 vs 0.730): dangling targets just
relocate the teleportation and add spurious inter-module links. Restricting to targets that already
have out-links gains +0.108.

**Corollary: the hypothesised second pass must not be done.** After one pass every dangling node has
out-links, so "promote patched nodes to first-choice targets" makes tier-1 degenerate into the
all-continuations row — it converts the +0.108 win into a −0.076 loss. Tier-1 eligibility has to be
computed from the **original** link structure, single pass.

**The cheap reformulation is dead.** Routing every dangling state at `b` through one extra *memoryless*
state node (`hub_b`, `physicalId=b`, carrying `q_b`) costs ×1.48–1.50 links instead of ×7.7–15.8 — but
the extra Markov step wrecks the partition (om2 AMI 0.324, om8 0.254 against base 0.730/0.784). Not a
cost dial, a different and much worse model.

**Truncation does not work on this family either.** The om first-order projection is dense (256 nodes,
50–100k edges) and `q_b` is nearly *uniform* over ~100–190 continuations — top-32 retains only 32–55%
of the mass. top-8 collapses to 1915 modules (AMI 0.193); top-32 keeps most of om2's gain at ×3.7 links
but keeps essentially none of om8's.

**Family verdict: om2 is the outlier, and the model change does not pay elsewhere.** `-C -2d --seed 123
-N10`, tier-1 patch, same binary and session per pair:

| net | dangling flow | ×links | base time | patched time | ×time | base mods | patched mods | base AMI | patched AMI | ΔAMI |
|---|--:|--:|--:|--:|--:|--:|--:|--:|--:|--:|
| om2 (8 planted) | 13.15% | 7.73 | 7.1–11.1 | 49.8 | ~5–7 | 638 | 182 | 0.7303 | 0.8379 | **+0.108** |
| om4 (16) | — | 7.70 | 8.4 | 82.8 | 9.9 | 173 | 138 | 0.9008 | 0.9071 | +0.006 |
| om5 (20) | — | 10.30 | 8.0 | 86.3 | 10.8 | 308 | 295 | 0.8791 | 0.8713 | **−0.008** |
| om6 (24) | — | 12.71 | 7.8 | 112.9 | 14.5 | 451 | 391 | 0.8495 | 0.8624 | +0.013 |
| om8 (32) | 14.24% | 15.84 | 11.1 | 223.6 | 20.1 | 921 | 739 | 0.7836 | 0.8008 | +0.017 |
| wikispeedia | 2.25% | 1.46 | 0.74 | 0.85 | 1.15 | 199 | 136 | (no planted truth) | | |

Four of five move by less than ±0.02 AMI while time goes ×10–20. **Both the om2 win and the om5 loss
are reproducible**, not seed luck — over seeds 123/456/789/1011, om2 base 0.7303/0.7200/0.7205/0.7071
vs patched 0.8379/0.8393/0.8402/0.8362 (**+0.119 ± 0.02, same sign 4/4**), om5 base
0.8791/0.8816/0.8804/0.8783 vs patched 0.8713/0.8709/0.8720/0.8694 (−0.009, same sign 4/4).

**Timing caveat.** om2 base ran 11.101 s and then 7.130 s in the same session with bit-identical output
(6.73927 bits, 638 modules) — ~35% spread, consistent with F48, so the ×time column is soft. om8's ×20
is far outside it.

**The premise does not survive the test, and the om2 win points somewhere else.** 13–14% of the flow
*is* teleported 0th-order, and correcting it to first order changes recovery by less than ±0.02 AMI on
om4/om5/om6/om8. Where it does help — om2 — the base search is also the one failing worst: 638 modules
for 8 planted (AMI 0.730), against om4's 173 for 16 (AMI 0.901). The patch's ×7.7 densification makes
om2 behave like its siblings, which reads as **compensating for the fragmentation/group-hysteresis
regime (F42, F47) rather than for a modelling defect**. Cheaper lead than a new flow model: find out why
om2 alone fragments to 638 modules, from the search side, at no ×10 time cost. The patch also preserves
the family's zero-co-physical-links property exactly (no first-order self-loops in any of these files),
so it is not disqualified structurally — it just does not earn its cost.

**If it is ever built anyway** it is shared code (`Network::postProcessInputData()` in `src/io/Network.cpp`,
after the multilayer expansion, on the CSR store) → **master through a PR**, behind a flag, plus a
`src/io/RunMetadata.cpp` fingerprint entry next to `multilayer_relax_*`. The multilayer relax model at
`Network.cpp:495` is the precedent: it materializes exactly this kind of aggregate-out-distribution
patch and offers `--multilayer-relax-limit` as the cost dial. The exact-and-cheap alternative is to keep
`q_b` implicit and teach the objective per-`(module, physical node)` `q_b` mass — tractable because each
state belongs to exactly one `q_b` support, but it touches FlowCalculator and every delta function in
both engines.

#### F50 addendum — the "premise does not survive" reading was wrong; the gate is neighbourhood locality, not flow share (2026-08-26)

Daniel pushed back on the recommendation: falling back to first order is *principally* better than
falling back to 0th, so the flag deserves recommending regardless of what the om family scores. Testing
the obvious defence of the null result showed it is not a defence at all — and gave the real gate.

**Hypothesis tested and refuted.** I expected the om family to be insensitive because its first-order
projection is dense (256 physical nodes, 50–100k edges), so first-order fallback ≈ 0th-order fallback
there. It is not: total variation between the tier-1 `q_b` and the global teleport distribution is
**0.994–0.997 on every network**, and `q_b`'s support is only **0.27–0.56% of state nodes** against
teleportation's 100%. The model change is drastic everywhere, om8 included. So the null on om4/5/6/8 is
not a weak instrument — those partitions are simply insensitive to where 14% of the flow is routed.

**What does separate the family is how far the fallback spreads over *physical* nodes:**

| net | dangling flow | `q_b` support (% of physical nodes) | ΔAMI |
|---|--:|--:|--:|
| om2 | 13.15% | **31.1%** | +0.108 |
| om5 | — | 58.7% | −0.008 |
| om8 | 14.24% | 61.1% | +0.017 |
| wikispeedia | 2.25% | **6.3%** | (no planted truth; 199 → 136 modules at ×1.15 time) |
| air30k | 4.5% (states) | 40.5% | untested |

The gain needs **both** a large dangling flow **and** a first-order neighbourhood that still carries
community information. om2 has the most localized fallback in the family (31%) and is the only member
that responds; om5/om6/om8 spread over ~60% of the physical nodes, so their fallback is concentrated at
state level yet community-uninformative, and routing the flow there changes nothing. wikispeedia is by
far the most localized (6.3%) and is the only real-world network in the set — its dangling flow is too
small for the effect to show, but it is the regime where the mechanism should pay.

**Consequence for F50's conclusion.** "The premise does not survive the test" was too strong. The
correct statement is that the om family is mostly the wrong place to test it: four of its five members
sit in the regime where a first-order fallback is drastic but uninformative. The mechanism is not
disproven, it is unvalidated — and the input class it should serve (sparse real-world order-2 path data,
where `q_b` spans a few percent of the physical nodes) is under-represented in the benchmark set by
exactly one network. The om2 search-fragmentation lead stands on its own and is still worth chasing, but
it is a separate question, not a substitute.

### F51 — Neither engine ever asks whether a level pays for itself: a closed-form prune pass takes 0.06–0.47% in bits off BOTH engines' final trees (2026-08-26)

Daniel's prompt: the columnar core only builds equal-depth partitions while OO can build ragged; with a
more flexible search including ragged trees it may improve. Probed with **no C++ changes**: post-process
final trees offline and let the engine referee. Parse the `.ftree` (its `*Links` lines carry every
module's enter/exit at 6 significant digits; the reconstructed hierarchical L matches the engine to
~1e-8 on webND, worst case ~2e-6), then greedily apply two local operations bottom-up wherever the
closed-form ΔL is negative, and score the result with `-C --no-infomap -c` (exact, and the ragged tree
round-trips bit-identically through the output writer). Binary: tip 60378779, v2.15.1, md5
`82624b207d96b1c391d3c6237af8ca1a`, `-N10 --seed 123`, single-thread release.

- **dissolve(m)**: splice module m out; its children become its parent's children. Only two codebook
  terms change (m's, gone, and the parent's, recomposed) — everything else in L is untouched.
- **flatten(m)**: m's whole subtree becomes one leaf module (the multi-level compound dissolve misses).

Two shape regimes, because dissolving a leaf module into a parent that keeps other module children
creates a MIXED module (leaf and submodule siblings), which the engine rejects by design (the #991
validation: "the codelength of such a module is not defined"):

- **Unconstrained (mixed allowed, offline arithmetic only):** webND 5.568529 → 5.516846, **−0.93% in
  bits**. This is the ceiling raggedness-by-removal could reach if mixed modules were ever priced.
- **Engine-legal shapes only** (dissolve restricted to modules-of-modules; a leaf module can only
  disappear via its parent's flatten): about a quarter of the ceiling survives, and every number below
  is engine-verified.

| network (`-N10 --seed 123`) | columnar `-C` | `-C` pruned | Δbits | OO | OO pruned | Δbits |
|---|--:|--:|--:|--:|--:|--:|
| ninetriangles | 3.38583082 | **3.371875026** | −0.412% | 3.38583082 | **3.371875026** | −0.412% |
| netscicoauthor2010 | 4.05454025 | 4.048287792 | −0.154% | 4.04354934 | **4.028232296** | −0.379% |
| powergrid | 4.74107206 | **4.718762202** | −0.471% | 4.75872920 | 4.740332445 | −0.387% |
| science2001 `-d` | 7.83343660 | 7.829055957 | −0.056% | 7.83638921 | **7.828830029** | −0.096% |
| web-NotreDame `-d` | 5.56852929 | 5.555790592 | −0.229% | 5.56592477 | **5.554600755** | −0.203% |
| jazz, politicalblogs (2-level) | — | 0 ops | = | | | |

Time axis: all gains are from a post-pass on finished trials — the searches are unchanged, so the run
times are the snapshot's. The pass itself is 2 greedy sweeps to convergence on every network tested,
closed-form local deltas over module aggregates (enter/exit/flow); on webND that is 44 620 modules and
~1 300 accepted ops, in-engine cost estimated well below wall-time resolution (to be measured in the
implementing PR, not asserted here).

**The finding that generalizes: this is NOT columnar-rigidity slack.** The OO trees are already ragged
(webND: leaf depths 3–13) and prune by just as much. Both engines decide every level while the
surrounding structure is still unsettled — OO keeps/discards submodules inside its recursion, the
columnar up-build fixes one global level per rung — and neither ever revisits the question after the
rest of the tree converges. On webND the prune takes the columnar tree **below the OO from-scratch
result** (5.555791 vs 5.56592477, −0.18%) at the columnar arm's 7× speed advantage; on ninetriangles it
beats the 3.38583082 both engines have agreed on for years (a 27-node toy: one of the three top groups
flattens, 9 leaves at depth 2, engine-verified 3.371875026).

**What pruning cannot do: create depth.** netsci is the boundary case: OO's 5-level tree pruned
(4.028232) stays 0.50% in bits below columnar's 4-level tree pruned (4.048288) — structure the up-build
never built cannot be recovered by removal. Search-native raggedness (per-branch deepening) is the
separate, larger gap; the OO rows show a converged ragged *search* still leaves 0.2–0.4% in bits for the
retrospective *pass*, so the pass is not made redundant by it.

**Warm starts are not a substitute for the pass.** OO `-c` on a pruned tree destroys the gain (powergrid
4.740332 → 4.77175, netsci 4.028232 → 4.04583 — it rebuilds with no input guard), and `-C -c` hands the
pruned trees back unchanged (the F-guard holds; the seeded columnar search cannot improve them at its own
granularity).

Scope and caveats: probe covers the base map equation only (first-order rows); memory/meta/regularized
rows are unprobed because their per-module terms differ — an in-engine implementation should compute
term deltas through the active objective's own per-node calc rather than re-deriving formulas. Greedy is
order-dependent in principle (bottom-up, dissolve preferred on ties); no attempt to certify optimality.
Cosmetic defect found on the way: scoring a ragged input of max depth 9 prints `Initial generated 4
levels` on the console while the written tree header correctly says 9 levels and L is exact — readout
only, filed here rather than fixed.

> **Renumbered on port (2026-09-05).** Written on 2026-08-19 as F42 on the unmerged local branch
> `columnar-native-ragged-eval`, which was never pushed and sat 30 commits behind. F42 has since been
> taken by another finding, so it is F52 here; the text is otherwise unchanged. The order-dependence
> it describes in `columnarSeedPathsFromTree` turned out to have a twin in the shared scoring path —
> see [#1067](https://github.com/mapequation/infomap/issues/1067).
### F52 — The ragged-tree fallback was one gate, not a missing feature (#824 follow-up, 2026-08-19; logged 2026-09-05)

`evaluateColumnarPartition` handed every ragged tree to the object-oriented scorer unless
`--non-redundant` was set. That fallback is what made `-C -c`'s guard compare **two different
objectives**: the search's value came from the columnar core, the input partition's from
`calcCodelengthOnTree`. On any objective the object-oriented side cannot express — L\*, or
`--meta-data` on higher-order input, where the columnar core composes two codebooks the OO side
composes neither of — the comparison prices different things.

**The machinery to score a ragged tree natively was already there, in full generality.**
`stampColumnarCodelengths` sums the phantom pass-through levels' complete breakdown entries into
`padCharge`, and the evaluation returns `L - padCharge`. Only the gate was missing:
`padDepth = nonRedundant ? padLeafPathsToUniformDepth(paths) : std::vector<int>()`. The comment
justifying that gate — a pass-through level costs 0 under L\* and real bits under L — is true and
beside the point, because the charge it names *is* the breakdown entry being subtracted.

**Why the subtraction is exact, and the one thing that makes it so.** A phantom `p` inserted
between module `x` and its real parent `P` is an exact copy of `x`'s flow / enter / exit / teleport
aggregates (`aggregateLevel` over a singleton assignment skips intra-group edges, so `p`'s edge set
is `x`'s). Every per-module term in the scorer reads only that module's own exit and its children's
enter — never a depth, a level count or a grandparent — so `P`'s term is unchanged (its child `p`
contributes the enter `x` did) and `x`'s term is unchanged. `p`'s whole cost is therefore its own
entry: `plogp(a+b) - plogp(a) - plogp(b)`, which on undirected input is exactly `2a`.

The load-bearing detail is that the duplicate is **appended**, and paths are coarsest-first, so `x`
keeps the level-1 leaf-codebook role. Prepending it would re-price `x` as a module-of-modules and
the cancellation would fail. Verified across all five corrections: four read level-1 quantities
only and are untouched; `BiasedEntropy` counts nodes and moves by exactly the phantom's own entry.

**Measured**: on `twotriangles_ragged_branches.tree` the native value reproduces the
object-oriented value to the digit for base, `-d`, `--entropy-corrected`, `--markov-time 0.8`,
`--preferred-number-of-modules 3` and `--non-redundant`; same on `states_ragged_branches.tree`. The
pass-through charge on that fixture is exactly 1/7 under base and 0 under L\*.

**A precondition that is enforced but was never written down.** The phantom is a single-child
pass-through only because no module has both a leaf child and a sub-module child. Under that shape
the padding is not an insertion at all — `P`'s direct leaf children get grouped into a genuinely new
module and the stamping would mark the **real** module `P` as phantom and subtract its term.
`validateClusterDataTreeShape` rejects such input (#898) and the search never builds it, but the
public `initTree(const NodePaths&)` does not validate, so a library caller can still reach it. Now
stated in the code.

**Two things ungating exposed that padding had been hiding.**

1. **A module-less tree is not a partition.** With every leaf path empty, padding hands each leaf a
   synthetic module of its own and scores the **singleton** partition. Under L\* that has been
   happening since the padding shipped: `-C --non-redundant --no-infomap` with no `--cluster-data`
   reports 3.220279696 on `twotriangles_flow` — the singleton L\*, not the module-less codelength.
   The base objective was shielded by the fallback. The guard is `haveModules()`, and it belongs
   there for both objectives; what L\* assigns to a module-less tree, and which engine computes it,
   is a separate question, since the stack needs at least one module level and the OO side has no
   L\* at all.

2. **The two objectives disagree about what a file means.** For a bare top-level leaf
   (`2 0.15 "A" 1` — a node in no module at all, which only hand-written or third-party cluster files
   contain: Infomap's own writer gives a one-node top module a full path, `3:1`) the repo pins two
   incompatible readings, each with a reasoned comment: under L\* the bare, explicit-module and
   rectangular spellings are one partition and score alike (2.187131226); under base the bare
   spelling is addressed in the **root's** codebook and gets no module codebook (2.714170945 against
   the explicit 3.014170945), with the note that base "must not move". Both are now implemented
   without an OO call — the synthetic module's charge is kept under L\* and subtracted under base —
   but the same file denoting different partitions depending on the objective is a modelling
   question, not an implementation detail. Related: `BiasedEntropy` over-charges that synthetic
   module under L\* by one per-node term, and `PreferredModulesCorrection`'s leaf-module count
   disagrees with the OO one by `max(0, #bare-top-level-leaves - 1)` and sits on `rootTerm`, which
   `padCharge` structurally never reaches.
#### F52 addendum — what the port actually changes, measured commit by commit (2026-09-05)

Ported onto the tip (`090d9ab9`) and measured against a tip-equivalent binary. Two things came out
differently from the original write-up.

**Commit 1 (score a ragged tree natively) changes no number I can construct.** On both ragged
fixtures the native value already equalled the object-oriented one on the tip, for every objective
tried — base, `-d`, `--entropy-corrected`, `--markov-time 0.8`, `--preferred-number-of-modules 3`,
`--non-redundant`, and `--meta-data` on the higher-order fixture. That is the *expected* outcome for
objectives OO can express, and the F52 argument was always about the ones it cannot; but no fixture in
the repo exercises that case, so the benefit stays structural — the columnar path stops depending on
the OO scorer at all (#832) — and is **not** demonstrated by a moved number. Stated plainly rather
than implied.

**Commit 2 (order-independent guard) fixes a silent wrong answer, and it is the whole measurable
win.** Three distinct binaries, `-C --no-infomap -c` on a tree whose one-node top module is written
as a bare top-level leaf:

| binary | bare row FIRST | bare row LAST | |
|---|--:|--:|---|
| tip (md5 4b63cea2…) | 3.02401125 | 2.714170945 | order-dependent |
| commit 1 only (baf353bd…) | 3.02401125 | 2.714170945 | order-dependent |
| commit 1+2 (02a498e8…) | **2.714170945** | 2.714170945 | order-independent |

So ungating rectangularization is *not* what sidesteps the defect — reading the guard off the paths
is. Worth recording because the opposite was inferred first, from the two-arm comparison alone, and
only the three-binary split showed it.

**The shared half is untouched and is now #1067.** `haveModules()` tests `m_root.firstChild` only, so
the same file still scores 3.02401125 vs 2.714170945 through the OO path in both arms. That is master
code and is not this branch's to fix.

**Cost: none.** Every benchmark row bit-identical — the five overlapping `-2d -c` planted seeds, the
five `-2d` free runs, air30k `-C -2` and `-C -d --regularized`, science2001, malaria — with
instructions retired within ±0.3%, which on this machine is noise. Expected by construction: the
`.clu` files in the set are rectangular, so the ragged path never fires.

#### F52 addendum 2 — Infomap never writes a bare top-level leaf (2026-09-07)

The original F42 text asserted, in passing, that a bare top-level leaf is "how Infomap's own writer
emits a one-node top module", and the comment on
`test/fixtures/clusters/twotriangles_top_level_leaf.tree` said the same. **Both are wrong**; both are
corrected in this commit rather than carried in and annotated, since neither had ever been committed
to this branch. Daniel caught it by reasoning rather than measurement: a one-node top module is still a module, so the writer has a
path to write; and if there were no modules at all, *every* row would be bare and uniform, so row
order could not matter. Both halves check out.

Measured. Seeding node A alone into module 3 and writing the tree gives

```
1:1 0.3  "C" 3      2:1 0.15 "D" 4      3:1 0.15 "A" 1   <- full path, not `3 0.15 "A" 1`
```

and the one-level fallback writes `1:1` … `1:6`, every leaf at depth 1. Swept the tree section of
every output mode for a bare top-level leaf — `.tree` and `.ftree`, base / `-d` / hierarchical, `-N1`
to `-N10`, on twotriangles_flow, ninetriangles, politicalblogs, science2001, air30k (+`_states`),
malaria (+`_states`): **zero in every one**. Infomap does write genuinely ragged trees — air30k's
output carries path depths 1, 2 and 3 at once — but every leaf it writes sits inside at least one
module. A bare top-level leaf means "in no module at all", which the search never produces.

An earlier sweep of mine appeared to find bare leaves in `.ftree` files; those were `*Links root` /
`*Links 1:2` header rows, which also have four-plus fields and no colon in field 1. The detector was
wrong, not the writer — worth recording as the second time in this session a plausible-looking
positive came from the instrument rather than the subject (cf. F48).

**Consequence.** The order dependence in F52's guard is real and reproduces, but only for input that
*mixes* bare top-level leaves with module paths, which is hand-written or third-party. It is not
reachable by a write-then-read round trip, so it is a robustness gap on external `--cluster-data`, not
a round-trip defect. #1067 has been corrected accordingly, and the likely right fix moved with it:
rejecting or warning on a mixed root (next to `validateClusterDataTreeShape`, #898) rather than making
`haveModules()` scan and silently picking one of the two pinned readings.

**F51 addendum — which question OO never asks, exactly; and the greedy order was hiding up to 6× of the gain (2026-09-07).**
Daniel's objection: OO builds the tree by recursively finding sub-modules and by design creates a
sub-level only when it lowers the codelength — so how can reverting any of that help? The op breakdown
answers it precisely. Re-run on the current tip (b28de77f, binary md5 `02a498e804c1e91c379aaa1901211190`;
every reconstructed L reproduces the 2026-08-26 values to the digit): **on all five OO trees, `flatten`
never fires — 100% of the gain is `dissolve`.** Reverting a sub-partition never pays on an OO tree, so
the per-module test in `partitionModuleRecursively` (`subCodelength < oldModuleCodelength −
minimumCodelengthImprovement`, `InfomapBase.cpp:4428`) is sound and Daniel's intuition holds for exactly
that decision. What pays is removing an *intermediate* module m whose children survive one level up in
its parent p — the comparison p→{c_i ∪ siblings} vs p→m→{c_i}, which no code path computes. OO makes
two tests along the build path and never the third:

1. **The super-level test is level-wide.** `findHierarchicalSuperModules` accepts a whole new level
   (`superCodelength < oldIndexLength − minimumCodelengthImprovement`, `:3949`): the super index codebook
   plus *all* super-module codebooks against the old index codebook. Super modules stand or fall
   together; none is asked whether it earns its own codebook. Every OO tree has a depth-1 dissolve.
2. **Inside the recursion the same thing happens again**, because the sub-Infomap runs
   `setOnlySuperModules(true)` (`:4410`) — a two-level partition plus super levels *within* the module,
   each accepted level-wide. And once m exists and its children are found, m is never revisited.

ninetriangles shows why a level-wide test cannot see it even with perfectly symmetric modules: removing
the whole super level costs **+0.131924 bits** (OO is right to keep it), yet each of the three identical
super modules shows a **+0.013956-bit** dissolve gain on its own — and only *one* may go, since after the
first the other two stop paying. The optimum of a symmetric network is a ragged tree, and no
all-or-nothing test finds it. science2001 is the large-module version: one top module with 233
sub-modules dissolves for **+0.021158 bits** (OO tree) / **+0.025500** (columnar), a single op worth
0.27–0.33% in bits.

**The greedy order mattered more than expected.** Sibling and ancestor gains interact (the ninetriangles
effect), so the bottom-up sweep with dissolve-preferred-on-ties under-reported: on science2001 columnar it
banked 0.0044 bits in two depth-1 ops where dissolving the big module first banks 0.0255. `prune-probe.py
--best-first` now applies the single largest remaining gain each step and recomputes only the candidates
an op can change (the parent, the parent's children, the ancestors' flatten gains). All engine-verified:

| network (`-N10 --seed 123`) | columnar `-C` | pruned, best-first | Δbits | OO | pruned, best-first | Δbits |
|---|--:|--:|--:|--:|--:|--:|
| ninetriangles | 3.38583082 | 3.371875026 | −0.412% | 3.38583082 | 3.371875026 | −0.412% |
| netscicoauthor2010 | 4.05454025 | 4.048287792 | −0.154% | 4.04354934 | **4.026557116** | −0.420% |
| powergrid | 4.74107206 | **4.717674237** | −0.494% | 4.75872920 | 4.736412597 | −0.469% |
| science2001 `-d` | 7.83343660 | **7.807937174** | −0.326% | 7.83638921 | 7.815231305 | −0.270% |
| web-NotreDame `-d` | 5.56852929 | 5.555685583 | −0.231% | 5.56592477 | **5.55442136** | −0.207% |

Where the ops sit: most are deep recursion intermediates (webND OO: 437 at depth 3, 412 at depth 4, of
~1 060), individually tiny; the depth-1 ones are few but the largest single gains. Columnar trees still
show a handful of small flattens (webND 335 ops for 0.0018 bits) — the up-build has no per-module
sub-partition test, so that leak is columnar-only and minor.

**Where the check belongs (Daniel's proposal: after creating level i in the recursion, test dissolving
level i−1).** Right mechanism, right algorithm — with one placement refinement: run it as a deterministic
**best-first pass after `recursivePartition()` joins** (and after the super-level build), not inside the
per-module tasks. (a) The outcome is the same either way — dissolving m does not change what the
recursion finds below it, since the c_i subnetworks are unchanged. (b) The gains interact: after
dissolving m into p, p itself may become dissolvable into *its* parent, whose task finished long before;
and among siblings only some should go. Creation order is the wrong order (science2001 above). (c) The
recursion is a parallel task graph whose correctness rests on per-module independence (`:4211–4217`); a
dissolve mutates the parent's children and codebook that sibling tasks read. (d) Depth-1 intermediates
come from the super-level build, not the recursion; one post-join pass covers both sources, and the same
pass serves the columnar materialized tree, which has no recursion. Per-module gain from what the nodes
already hold: `parent.codelength + m.codelength − indexTerm(parent with m's children in m's place)`,
computed through the active objective so composed objectives are exact. The `Initial generated 4 levels`
readout defect persists on this binary (webND OO pruned: 9-level tree, console says 4).

**F51 second addendum — filed and implemented for the OO engine (2026-09-07).** Issue #1074 carries both
tracks; PR #1075 (master) adds `InfomapBase::dissolveUnprofitableModules()` after `recursivePartition()`,
best-first, priced through the objective on a reversibly spliced `InfoNode` tree. Per trial before the
best-of-N pick, which is why science2001 lands at 7.805465772 rather than the 7.815231305 of pruning the
base winner alone. Cost: +0.05…+0.56% in instructions retired, wall within noise. The columnar engine is to
get its own pruning on its own structures (Daniel: do not couple it to the InfoNode materialization,
which is going away) — the open design point is that the stack holds one level per leaf, so a ragged
result needs a representation of its own there.
PR #1075 merged into master as `cacf8ff8` (2026-09-07). The OO arm of every hierarchical row moves when
master is next synced in, so that sync's snapshot has to re-measure OO; the columnar arm is unchanged
until the columnar-native pruning (#1074, second track) lands.
The `Initial generated 4 levels` readout defect noted in the F51 addendum is #1036, fixed by PR #1040
(`numLevels()` becomes the tree's depth; the first-child walk stays private for the search) — brought up
to date with master on 2026-09-07 after two weeks unmerged. Reaches this branch with the next sync.

**Sync (2026-09-08): master #1044–#1076 merged into the branch (PR into `columnar-hierarchical-core`).**
Merge `54e1158f`. The three hierarchical-search PRs (#1075 dissolve, #1040 numLevels, #1076 parse
`--cluster-data` once) move only the OO arm; every columnar row is bit-identical old vs new, so this
sync re-measures OO (the prior sync carried it from a log). OO improves on every hierarchical network
(#1075): ninetriangles −0.41%, netsci −0.42%, powergrid −0.47%, science2001 −0.39%, web-NotreDame
−0.21% in bits. The planted `--no-infomap -c` scoring rows the previous sync attempt would have shipped
at +7% instructions (#1051's second parse) are +0.3–0.4% here, because #1076 lands in the same sync.
Consequence for #1074's columnar track: on web-NotreDame the columnar `-C` result (5.5685) is now 0.25%
in bits *above* the OO arm (5.5544), because OO got the dissolve pass and the columnar engine has not —
that gap is exactly what the columnar-native pruning is to close.

### F53 — Columnar-native dissolve of unprofitable levels (the #1074 second track): implemented, land pending option B (2026-09-08)

Columnar counterpart of the OO dissolve (#1075). WIP on branch `columnar-dissolve`
(pushed; commit `41866909`, based on the sync branch `sync-master-into-columnar-1076`).
NOT yet snapshotted, PR'd, or landed — paused on a perf trade-off (below).

**What it does.** The equal-depth columnar stack cannot represent a ragged optimum, so a
terminal pass removes every intermediate module-of-modules whose index codebook no longer
pays for itself (children lift into the parent), best-first, exact per-node delta on the
base module-of-modules term + the entropy-bias free-parameter term.

**Design that made it clean and decoupled from InfoNode (which is being removed):**
- Dissolve moves ONLY module-of-modules terms, which are pure base for
  mem/meta/lossy/regularized (their corrections live on leaf modules, never touched) — so
  the only correction-specific term is the entropy bias's −1 free parameter per removed
  node. Teleport is already folded into the stack's enter/exit (buildStackTerms).
- Logic in `ColumnarTwoLevel::dissolveUnprofitableLevels` (ColumnarObjectiveScore.cpp): builds
  a module-tree from buildStackTerms, best-first heap dissolve, emits ragged per-leaf paths
  in `m_dissolvedPaths` (toNodePaths emits them; the rectangular stack is left untouched).
- `InfomapBase::dissolveColumnarBest` scores the ragged proposal on the TRUE objective via
  the existing ragged `evaluateColumnarPartition` (pad + score + stamp, #1070) and keeps it
  only when lower — so it is never-worse on every objective and reverts an L* proposal
  (base-estimated, not an L* gain).
- Runs ONCE PER RUN after deep repair, not per trial. A per-trial version regressed
  memory/state `-N10` (malaria +0.81%): the per-trial ragged winner is fed to the per-run
  deep repair, whose `seedHierarchyFromLeafPaths` rejects ragged, forfeiting the (larger)
  repair gain. Placement fixed that — all rows better-or-same.
- Guards: `ColumnarCorrection::blocksLevelDissolve()` (PreferredModules → true, the
  |K−K_pref| bias is tree-level), no-op on two-level, and the never-worse score.

**Results (old = sync tip `533d4455`; new = `41866909`; `--seed 123`, interleaved instr):**
bits 25 better / 0 worse / 71 same. Headline `-N10`: ninetriangles 3.38583082→3.371875026
(−0.41%), powergrid −0.49%, science2001 −0.33%, netsci −0.14%, web-NotreDame
5.568529293→5.556421705 (−0.22%, now ~level with the OO arm 5.55442136), om8 `-d` −0.40%,
memory/meta/regularized all better (malaria −0.068%, air30k −0.003%). Preferred-modules and
L* never-worse (SAME). Verified 32/32 native at OPENMP=1/0/features, python 855, doctests 40,
SWIG fresh. Two new tests in test_partition.cpp (ragged optimum; never-worse-on-L*). The
`-N10` best-trial lifecycle assertions were loosened `== → <=` (a terminal winner pass can
lower below the best trial, as deep repair already can). A/B driver + full results saved:
`columnar_wip/bench-dissolve.py`, `columnar_wip/dissolve-ab-results.tsv`.

**THE OPEN TRADE (why it is not landed) — web-NotreDame `-C -d -N10`: −0.2174% bits for
+5.79% instructions** (183→194G). Other `-N10` rows ≤ +2.8%, all with bit gains. Because it
is a once-per-run POST-pass, single-trial runs pay the full setup: webND `-N1` +70% instr,
om4 `-d -N1` +77% with no gain on that config. Reported per the marginal-trade rule.

**OPTION B (next session's task): halve the webND cost.** `dissolveColumnarBest` currently
builds the columnar optimizer TWICE — once to seed + dissolve (setupColumnarOptimizer +
seedHierarchyFromLeafPaths), once inside `evaluateColumnarPartition` to score+stamp the
ragged tree. For base + additive corrections the ragged codelength is EXACT from the
dissolve's own accounting (`startL − totalGain`, which `dissolveUnprofitableLevels` currently
discards by returning startL), so the decision rescore is unnecessary there; only L* needs
the true rescore. Reuse the first build (and/or stamp from the module-tree's own per-node
terms) to avoid the second. Target: webND `-N10` +5.79% → ~+3% and the `-N1` costs down
proportionally, bits unchanged. Then re-measure the full A/B, refresh the snapshot.

**REMAINING TO LAND (after B, or now if shipping A):**
1. Refresh `columnar_wip/columnar-pr-performance-section.md` to the COMBINED sync+dissolve
   state (the sync snapshot currently says "columnar bit-identical" — false once dissolve is
   in; the columnar arm now improves). Old = sync tip; include the old-vs-new columnar `-C`
   and `-C -2` tables.
2. Open the columnar-dissolve PR with base = `sync-master-into-columnar-1076` (a stacked PR;
   per CLAUDE.md it cannot merge via API — land it locally into the sync branch).
3. Land BOTH dissolves together: merge columnar-dissolve into the sync branch, re-verify the
   fast-forward ancestry, then the single fast-forward push lands sync (#1077) + this.

**DEFERRED (documented, not blockers):** flatten operator (columnar-only small extra gain,
F51 probe showed ~0.002 bits on webND; dissolve-only matches the OO mechanism, which never
flattens); L*-aware dissolve proposal (currently reverts under L*).

### F54 — The dissolve pass's cost was not the second build: a profile, four fixes, and what a ragged seed can and cannot do (2026-09-08)

Follow-up to F53 (branch `columnar-dissolve`, commits `b6ed959d`, `dd4627ab`, `7da0aef0` and
`3566826a` and `ac1f4e26` on top of `f2dea4d3`). F53 left the pass unlanded on one trade — web-NotreDame `-C -d -N1` +70%
instructions, om4 `-d -N1` +77% with no bit gain — and named "option B" (skip the second
optimizer build) as the fix. Per the measurement discipline, the pass was **profiled before
attributing** (`sample`, 1 ms, web-NotreDame `-d -N1` and om4 `-d -N1`, both on the F53 tip).

**What the profile said (web-NotreDame `-d -N1`, 1048 samples ≈ 1.05 s inside
maybeDeepRepairBest, plus the caller's re-materialization outside it; total new − old ≈ 1.7 s):**

| where | samples | note |
|---|--:|---|
| `initTree(raggedPaths)` — the scoring materialization | 328 | InfoNode rebuild of 325k leaves |
| `evaluateColumnarPartition()` — the decision re-score | 313 | seedHierarchyFromLeafPaths 219 (of which the `std::map<std::vector<int>>` prefix compaction ≈ 95, aggregateLevel 63), leafModulePathsFromTree 52, stamp 19 |
| `dissolveUnprofitableLevels` — the pass itself | 192 | 170 in the gain lambda, 104 of those in `log2` |
| `seedHierarchyFromLeafPaths` — build 1 | 151 | compaction ≈ 91 |
| caller: `initTree(bestTree)` + `restampColumnarCodelengths()` | ≈ 600 | inferred, not sampled: total new − old ≈ 1.7 s minus the 1.05 s measured inside |

**om4 `-d -N1`: 302 of 999 samples in `dissolveUnprofitableLevels` itself** — 30% of the run in
a pass whose proposal was then rejected. Not the second build at all.

**Findings and commits:**

1. **The gain loop was O(degree²) per dissolve** (`b6ed959d`). `dissolveGain(m)` re-derived the
   parent's term by walking its whole child list, and every dissolve re-offered every sibling,
   each re-offer walking the list again. om4's search result (a tree the run then threw away
   for the one-level solution) has a parent with thousands of children. Fix: per-parent running
   sums of the children's enter and plogp(enter) — term, gain and apply are O(1); the pass is
   O(N + Σ re-offered degrees). Same best-first order, same tie-break, same results (bits
   identical on every A/B row; see below).

2. **The entropy-bias gain was not exact for a node without an exit codeword** (same commit).
   `BiasedEntropyCorrection::hierarchicalCorrection` counts one free parameter less for a node
   that is its parent's only child all the way up to the root ("every level of size one").
   Dissolving such a node saves nothing on that term — its children keep exactly the exit
   codewords they had — but the pass credited a full parameter. Only one shape reaches it, a
   sole top module, and its base gain is 0 too, so the F53 code proposed a dissolve the true
   objective then rejected (a materialization and a re-score for nothing). Now the gain is
   exact, which is what makes 3 safe.

3. **Option B, done right** (`dd4627ab`): the pass returns `startL − Σgains` and
   `dissolveColumnarBest` decides on it directly for every objective but L*. No
   `initTree(proposal)`, no scoring `evaluateColumnarPartition`, no revert `initTree` — a
   rejected proposal never touches the tree. **Why it is exact:** a dissolve moves base
   module-of-modules terms (teleportation already folded into the stack's enter/exit) and the
   entropy bias's parameter count, nothing else; every other correction is a function of the
   leaf modules — Meta/Mem/Lossy read `hierLeafModule(i)` and `hierLevelSize(1)` only;
   PreferredModules blocks the pass. Closed end to end by a new test: for each configuration
   where the pass fires on ninetriangles (base, `--entropy-corrected`, `-d --entropy-corrected`,
   `--markov-time 0.8`, plus a five-trial run added in 5) the reported codelength equals
   `--no-infomap -c` on the written tree, and the per-node stamps sum to it. L* keeps the re-score (its module-of-modules term is the non-redundant
   index codebook, which the pass does not price). Also: a `dissolve_s` key in
   `--timing-json`, so the once-per-run cost is attributable rather than inferred.

4. **The seed's id compaction** (`7da0aef0`): `seedHierarchyFromLeafPaths` keyed a `std::map`
   by a `std::vector<int>` copy of each leaf's path prefix, per leaf per level. A level-j module
   is the pair (level-(j+1) module, next path element), so one 64-bit key per leaf in an
   `unordered_map`, coarsest level first, first-seen order preserved — the same stack. This is
   paid by every `-c` warm start, every `evaluateColumnarPartition` (the `-N10` best restore,
   `--no-infomap -c`) and both winner passes.

5. **Then the rest of the -N1 cost, which was never the pass** (`3566826a`). With 1–4 in, a
   profile of web-NotreDame `-d -N1` put the post-pass at 617 samples: the caller's
   `initTree` of the ragged winner 276, the re-score to stamp it 154, the seed build 148 —
   and the dissolve loop under 12. Daniel's rule for this PR: -N1 must not bear
   unnecessary cost. Three paths were put to him: (A) keep the once-per-run placement
   and trim it (stamp from the pass's terms, splice the InfoNode tree in place — the seed
   build stays, ≈ +4–5%); (B) run the dissolve inside each trial on the trial's own stack
   and carry the rectangular paths alongside the ragged result so the deep repair still
   gets a rectangular seed (≈ +1%, but -N10 then selects on the dissolved codelength);
   (C) land as is. He rejected B as unnecessarily complex (two trees in parallel, more
   memory) and accepted some InfoNode coupling since output relies on the InfoNode
   materialization today. What landed is A plus the one thing A lacked: the trial's
   optimizer now outlives the trial (`m_columnarTrialStack`, one alive at a time,
   released after the pass), and when the last serial trial won and nothing changed its
   tree the pass runs on that stack — no optimizer, no seed, no aggregation. The
   accepted proposal is spliced into the materialized tree in place
   (`InfoNode::liftChildrenIntoParent`/`destroyLifted`, the OO pass's own operation,
   after walking tree and stack side by side and validating in full), and the kept
   nodes are stamped from the pass's terms through a new
   `ColumnarCorrection::dissolveNodeCharge` hook (entropy: a parameter per child, one
   less without an exit codeword — the breakdown's own attribution). The pre-existing
   tree round-trip test caught the one thing the splice left stale: `getIndexCodelength()`
   fell back to the OO optimizer's value for the RECTANGULAR tree (0.0990602 reported vs
   0.320153 re-scored); the root's term on the dissolved tree is now the index codelength.
   **-N1 instructions vs the sync tip (attribution table below): web-NotreDame `-d` +1.9%
   (F53's tip was +70.9%), om4 `-d` +1.1%, powergrid +1.8%, science2001 `-d` −0.0%**, bits
   identical to F53's everywhere. One observable consequence: the trial's own stack numbers
   modules differently from a re-seeded one, so an exact tie resolves the other way —
   powergrid `-N1` keeps a 52-node module where the re-seeded pass (V3, and any -N10 whose
   winner is not the last trial) kept a 220-node one, L 4.730850311658421 vs
   4.7308503116584175 (3.5e-15 apart). Deterministic per command; not a contract between
   paths.

**Why the OO pass's extra candidate is not needed.** `dissolveUnprofitableModules` also
dissolves a leaf module that is its parent's only child (the parent becomes the leaf module).
Counting single-child parents in the columnar output trees (new web-NotreDame `-N1`: 6327
leaf modules of one node, 1183 modules-of-modules above a single leaf module, 157 above a single
module-of-modules) looked like a missed opportunity. It is not: that parent p has the same node
set as its only child, so dissolving p into ITS parent gives the identical tree for the identical
gain (p's own term; the grandparent's term is unchanged because the child's enter is p's), and p
is already a candidate. What survives is the zero-exit chains — `term(p) = plogp(0+e) − plogp(e) − 0
= 0` on a directed web graph's dangling parts — whose gain is 0 under both engines. So the
remaining columnar–OO gap on web-NotreDame (5.5564 vs 5.5544, 0.036%) is search quality, not the
candidate set.

**Per-feature attribution** (interleaved, `--seed 123`, instructions retired; `old` = sync tip
`533d4455`, V0 = F53 tip `f2dea4d3`, V1 = +O(1) gains/exact entropy, V2 = +option B, V3 = +fast
compaction, V4 = +own stack / in-place splice / stamp from terms; this PR is V4 + `ac1f4e26`, the
flat-winner skip, which touches no row of this subset):

| configuration | old bits | new bits | old instr | V0 | V1 | V2 | V3 | **V4** | old→V4 time (min) |
|---|--:|--:|--:|--:|--:|--:|--:|--:|--:|
| web-NotreDame -d -N1 | 5.56852929 | 5.5564217 (-0.2174%) | 23.88G | +70.9% | +56.0% | +33.5% | +19.2% | **+1.9%** | 2.302s → 2.390s |
| om4 -d -N1 | 7.9829318 | 7.9829318 (=) | 7.63G | +81.3% | +19.5% | +3.9% | +1.0% | **+1.1%** | 0.759s → 0.749s |
| powergrid -N1 | 4.75504777 | 4.73085031 (-0.5089%) | 0.36G | +39.5% | +39.3% | +23.8% | +15.3% | **+1.8%** | 0.025s → 0.026s |
| science2001 -d -N1 | 7.8334366 | 7.80793717 (-0.3255%) | 5.69G | +6.1% | +6.0% | +3.8% | +3.3% | **-0.0%** | 0.395s → 0.391s |
| malaria -N1 | 7.50222401 | 7.49198036 (-0.1365%) | 5.29G | +2.4% | +2.3% | +1.4% | +1.3% | **-0.0%** | 0.363s → 0.360s |
| om8 -d -N1 | 6.99609633 | 6.96753576 (-0.4082%) | 7.49G | +26.8% | +24.8% | +15.1% | +8.5% | **-0.5%** | 0.807s → 0.808s |
| powergrid -N10 | 4.74107206 | 4.71776024 (-0.4917%) | 2.82G | +2.8% | +2.7% | +0.8% | -0.3% | **-0.5%** | 0.274s → 0.238s |
| web-NotreDame -d -N10 | 5.56852929 | 5.5564217 (-0.2174%) | 183.05G | +5.8% | +3.9% | +0.9% | -1.0% | **-0.9%** | 19.822s → 19.706s |
| science2001 -d -N10 | 7.8334366 | 7.80793717 (-0.3255%) | 34.05G | +0.6% | +0.6% | +0.3% | +0.2% | **-0.0%** | 2.953s → 2.972s |
| malaria -N10 | 7.39750171 | 7.39244259 (-0.0684%) | 37.49G | +0.3% | +0.3% | +0.1% | +0.1% | **+0.0%** | 3.094s → 3.069s |
| netsci -N10 | 4.05454025 | 4.04885795 (-0.1401%) | 0.31G | +2.1% | +0.3% | -1.1% | -1.8% | **-2.2%** | 0.023s → 0.022s |

Instructions retired, delta vs `old`; interleaved, 2 reps for `-N1` rows (min), 1 for `-N10`. Bits are identical across V0–V4 on every row. `dissolve_s` (V4): web-NotreDame `-N1` 0.045 s, `-N10` 0.436 s — at `-N10` the winner was not the last trial, so the key now includes the winner's one materialization that best_restore used to pay.

**Full A/B (old = sync tip `533d4455`, new = this PR `ac1f4e26`, md5 `791a8045…`):** 437 rows, every configuration of the
snapshot plus the OO arm re-measured for the OO-vs-columnar tables (one session, one instrument).
**Bits: 25 rows better, 0 worse, 71 identical — and bit-identical to the F53 A/B on all 222 shared
(key, label, arm) rows**, so the four cost fixes changed no result; the 29 OO rows are identical to
the sync snapshot's. Instructions: every `-N10` row at or below old where the pass fires
(web-NotreDame `-C -d -N10` −0.95%, powergrid −0.53%); three `-N1` rows over the +1% line —
web-NotreDame `-d` +1.88% (2.30 → 2.39 s) for −0.22% bits, powergrid +1.80% for −0.51% bits, and om4
`-d` +1.09% for no gain, the fallback-tree case above. The OO `-2 -N10 --meta-data` row on air30k was
killed after 104 CPU-minutes (62,000G instructions and counting) and recorded NA — the same row the
sync snapshot has no entry for; the OO `-N10 --meta-data` row is `-N1` as before. The machine carried
a desktop load throughout (load average 6–17, 18 GB of swap in use), so wall times sit above the sync
session's on both arms; interleaving keeps the comparison fair and instr is load-independent.
Snapshot: `columnar_wip/columnar-pr-performance-section.md`; rows: `columnar_wip/dissolve-ab-results.tsv`.

**Answer to "can a ragged tree be tuned further?" (asked 2026-09-08).** Not today, and the
dissolve makes the question sharper because its output IS ragged. Measured: feed the dissolved
powergrid tree back with `-C -N1 -c` → `columnarSeedPathsFromTree` squares it to the mode depth
(F52), the search continues from that squared seed and ends at 4.745210893, worse than the input's
4.730850312, so the #824 guard hands the input back unchanged; science2001 the same (7.836197647
vs 7.807937174). The terminal dissolve does not run on a kept ragged input either
(`seedHierarchyFromLeafPaths` is strict-depth). So a ragged tree round-trips exactly (scored via
the padding theorem of #1070) but is a dead end for tuning; the deep repair rejects it too.

**The design that would fix it, for a separate PR:** make a unary module — a module-of-modules
with exactly one child — cost 0 in the stack's objective and in the search's move deltas. That
is not a new approximation: a unary node's term is `plogp(ex+e) − plogp(e) − plogp(ex) > 0`
whenever `ex > 0`, so no optimal tree has one, and pricing it at 0 makes the rectangular stack's
objective equal to the codelength of the ragged tree obtained by collapsing every unary chain —
exactly the padCharge theorem evaluateColumnarPartition already relies on for scoring, applied to
the search. Any ragged tree pads to a rectangular stack whose phantoms are unary chains between a
real module and its leaf module (padLeafPathsToUniformDepth appends the finest id), so under that
rule a ragged seed is exact, the search can polish it at every level, the deep repair can accept
it, and the dissolve pass becomes the operator that turns "children lifted into the parent" into
that representation. Cost: the unary rule is a discontinuity in the module-of-modules term
(child count 1 ↔ 2) that every level's move delta has to see. Not started; F53's "L*-aware
dissolve" and the flatten operator (F51) stay deferred as well.

**A pre-existing bug seen on the way, recorded, not touched (columnar-only, so a sub-PR into the
branch):** the columnar one-level fallback in `columnarPartition` ("worse codelength than one-level,
putting all nodes in one module") calls `InfoNode::replaceChildrenWithOneNode()`, which wraps the
root's children under one new node and then removes exactly ONE level (`replaceChildrenWithGrandChildren`).
On a two-level tree — the only shape the OO fallback at the analogous site ever sees — that yields
root → module → leaves. On the columnar search's multi-level result it yields root → module → the old
level-2 modules → … → leaves: om4 `-d -N1` writes a tree "partitioned into 4 levels with 1 top
modules", all 76513 leaves at depth 4, under a header that says `codelength 7.98293` (the one-level
value) and `relative codelength savings -2.2e-14%`. The file's partition and its headline disagree.
Fix (three lines, not made here): after the wrap, `while (!module.firstChild->isLeaf())
module.replaceChildrenWithGrandChildren();` so the module holds the leaves directly. It touches this
PR only in cost: the pass seeds and scores that 4-level tree (its proposal cannot beat the one-level
bar), 0.018 s of om4 `-d -N1` = **+1.1% instructions for no bit gain, the one row of the A/B over the
1% line without a gain**. With the fallback flattened the tree is flat and `ac1f4e26` skips the pass.

`ac1f4e26` itself: **skip the pass on a flat winner** — `!isFlatTree(result.bestTree)` after the deep
repair. A two-level-shaped winner has no interior level to dissolve, so nothing is built or scored to
find that out (a flat-first trial that won, or a network whose best is two-level).

**F53 correction (L\*).** F53 reported "Preferred-modules and L\* never-worse (SAME)". Never-worse
holds by construction (the L\* path re-scores the proposal on L\* and keeps it only if lower), but SAME
was not checked — F53's A/B ran the `--non-redundant` rows on the new binary only, with nothing to
compare against. Read against the sync snapshot's L\* table, 4 of 15 rows moved, all down:
web-NotreDame 5.517073626 → 5.512433077 (−0.084% bits, 184.1G → 182.5G instr), air30k (meta)
7.215299774 → 7.192724425 (−0.313%, 85.8G → 85.9G), air30k (reg.) −0.009% and air30k −0.002% at
unchanged instr. So the base-estimated proposal is a usable L\* proposal more often than F53 assumed,
and the "L\*-aware dissolve" stays deferred on its merits (a better proposal), not because the current
one never lands.

**Addendum (same day): the fallback bug is fixed in this PR after all** (`1a67e6c7`, on Daniel's
call). `columnarPartition`'s one-level fallback now lifts until the single module's children are the
leaves (`while (!module.firstChild->isLeaf()) module.replaceChildrenWithGrandChildren();`), so om4
`-d -N1` writes "partitioned into 2 levels with 1 top modules", the file re-scores to its own header
with `--no-infomap -c` (7.9829318), the flat-winner skip spares the pass (`dissolve_s` 0), and the run
retires fewer instructions than the sync tip — 7.62G → 7.11G instructions (-6.8%), 0.746 → 0.693 s, interleaved min of 3, in the re-run A/B — because a four-level tree no longer
reaches the per-level statistics and the writer. No unit fixture: twenty random and weakly structured
small graphs that trigger the fallback all do so from a two-level search result, where the old call was
already right; om4 is the verification. The five `-d --regularized -N1` rows of the overlapping family hit the same fallback and went from 3 to 2 levels too, bits unchanged (the one-level codelength). Why the shared `InfoNode::replaceChildrenWithOneNode` was
right for one engine and wrong for the other: it is an InfoNode operation, not an engine's — "wrap the
children under one node, then drop one level" — and the OO fallback calls it on a tree that IS
two-level at that point (`hierarchicalPartition` collapses before the super-level build), while the
columnar fallback calls it on the fully materialized multi-level result. The columnar engine still
materializes into InfoNodes for output, which is the only reason the fallback touches InfoNode at all;
once the columnar core owns output the fallback becomes "write the one-module partition from the
stack" and the question disappears.

Also in the follow-up commits: the dissolve round-trip test accepts a flat outcome (`63a06dea`) —
`-d --entropy-corrected` dissolves all three ninetriangles super-modules on Linux and Windows and
keeps two on macOS, a libm tie — and the driver drops the OO `-2 -N10 --meta-data` row on air30k, which
never finishes (104 CPU-minutes, 62,000G instructions when killed).

### F55 — Planted vs search across the whole overlapping family, at both trigram densities (2026-09-09)

Prompted by two holes in the benchmark set: om3 and om7 were missing, and every om existed at one
trigram density only (om2 at E50000, the rest at E100000) although the regularized failures had not
repeated across densities — om2 `--regularized` failed at E50000, om4 / om5 at E100000 (F47). A third
question came with it: the snapshot's planted rows were labelled `--no-infomap -c`, which reads as an
undirected evaluation. They were not — every planted run in `dissolve-ab-results.tsv` carries `-2d`;
only the label dropped it. The label now says `-2d --no-infomap -c`.

**Generator and provenance.** The five existing files are Andrea Lancichinetti's trigram sampler
(`build_syn_network` in the higher-order-regularization paper project, "Andrea's code"; the file stem is
its `get_suffix`). It is not an LFR run and not the `networks` package, whose `generate.lfr(..., on, om)`
makes first-order overlapping graphs only. The original is unseeded (Python `random`, no seed), so
"sample1" of those five cannot be regenerated byte for byte and nothing in this log records who ran it.
The nine new files — om3 / om7 at E100000, om2 at E100000, om3–om8 at E50000 — come from a line-by-line
port with `random.seed(sample)` added, `columnar_wip/make-om-network.py`; a throwaway om2 E50000 sample
from the port has the same shape as the original (8 × 64 cover, 28 008 states against 28 203).

**Measurement.** All 14 networks on one binary (tip `d9210b51`, md5 `b0b878cca7afa6976779d02cb3851fb1`,
`MODE=release OPENMP=0`), `-C --seed 123`: planted (`-2d --no-infomap -c`), one-level (printed in every
summary), free `-2d -N10`, free `-d -N10`, plain and `--regularized` — 84 runs, single pass, engine
`timing.total_s`. Full tables in `benchmark-networks.md`; rows in `columnar-search-runs.tsv`, batch
`om-family-summary`. Times are not a comparison instrument here (one run each on a loaded machine,
load 7–9): E100000 searches 5.1–12.2 s, E50000 searches 3.7–9.4 s, planted evaluations 0.08–0.31 s.

What the two densities show:

- **E100000 is the recovery regime.** Planted is 12.7–14.8% below one-level on the plain objective, and
  2.5–12.5% below it regularized for om ≤ 5. The free search lands 0.13–1.34% (plain) and 0.21–0.37%
  (regularized, om2–om4) below planted, with 60–921 top modules against 8–32 planted — the memory
  objective's optimum is finer than the planted cover on every row. om2 E100000 `--regularized` is the
  first row where the regularized search reaches the planted *scale*: 9 top modules against 8 planted,
  6.950 against 6.965 bits.
- **E50000 for om ≥ 3 is a different regime.** 1.40 → 0.97 links per state. The plain optimum is a
  forest of thousands of modules (om8: `-2d` 3.859 with 7 985 modules, `-d` 2.883 with 4 367 at 5
  levels, against planted 7.034 and one-level 7.991), so planted is no reference; under `--regularized`
  planted is worse than one-level on all six (8.14 → 9.61 against 7.97 → 7.99) while the search sits
  0.06–0.5% below one-level with 8–49 modules. These rows guard the fragmentation path of the search,
  not recovery of the cover.
- **One planted-vs-search gap remains: om5 E100000 `--regularized`, +2.26% bits** (7.9675 against
  planted 7.7918; `-d` 7.9650, +2.22%), unchanged since F47 and tracked as #1042. om2 and om4
  `--regularized`, failures in F47, are now 0.46% and 0.36% below planted; om3 and om7 are below planted
  at both densities on both objectives.
- **One hierarchical-vs-two-level gap on this binary: om8 E100000 plain `-d` 6.959 against `-2d`
  6.887 (+1.05% bits, 203 modules at 4 levels against 921 at 2).** #1041 recorded `-d` 4–14% worse
  than `-2d` on all five networks; on this binary every other row has `-d` at or below `-2d`, and at
  E50000 the hierarchy is where the gain is (om8: −25% bits from `-2d` to `-d`). #1041's seeded
  6.718 on om8 still stands, so the row's true gap is 3.6%, not 1%.
- om7 E100000 confirms F47's om6 / om8 observation as a trend: planted `--regularized` is worse than
  one-level from om6 up (8.03, 8.13, 8.29 against 7.99).

Bookkeeping: om3 / om7 are added to `bench-dissolve.py`'s family list so the next engine PR's snapshot
carries them; the E50000 variants of om3–om8 and om2 E100000 are in `benchmark-networks.md` and should
join the snapshot's regularized rows, since that is the density on which om2 used to fail.

### F56 — #1041 closed at the gate and at the fallback; #1042 is a landscape both engines fail on (2026-09-10)

Throwaway experiment binary at the tip `a02dc105`, `COLUMNAR_DEBUG` plus env-gated variants, never
committed; the production change is the PR this snapshot belongs to. All `--seed 123`, `MODE=release
OPENMP=0`, engine `timing.total_s`.

**What `-C -d` does on the family (`[screen]` / `[flat-first]` prints, E100000).** Trial 1 is
hierarchical-first: the fine-blocks up-build lands at 7.155 / 7.177 (superAgg 0 / 1) on om8 and refines
to 6.996 (4 levels, 206 top); on om4 it lands at 8.57 / 8.62, refines to 8.327 — worse than one-level
7.983 — and InfomapBase collapses the trial to one module; om3 the same at 8.447 against 7.975. Trial 2
is flat-first: on om4 / om3 the probe passes the gate (est / build 0.911 / 0.811) and the completed flat
stack wins at 6.883 / 6.827; on om8 the probe reads 7.257 against a build of 7.156, ratio 1.014, and
the 0.5% gate **skips** — although `-2d` on the same seed reaches 7.000, and its trial 1 6.9645 → deep
repair 6.893. The gate's calibration (F21: refinement gains more than completion, so a generous margin
only buys false positives) is inverted on this family: completion 7.257 → 7.000 (3.5%), refinement
7.156 → 7.001 (2.2%). The escalation of the probe's own regroup ladder is the signal that separates the
two regimes — it fires on every om row and on none of the healthy rows.

**Arms, one experiment binary, 20 rows, arms interleaved per row:**

| arm | what | effect |
|---|---|---|
| esc | complete the flat pipeline when the probe's ladder escalated | om8 `-d -N10` 6.959413622 → **6.887234466** (= `-2d`); every other row bit-identical, times within noise |
| always | probe every trial (+ esc) | om4 / om8 `-N1` fixed, but +160% s at `-N1`, air30k +13% s, **malaria +0.11% bits worse**, om7 +0.011% worse |
| complete | unconditional flat completion every trial | **netsci +0.95%, powergrid +6.4%, science2001 +0.34% bits worse** — the flat-bottom up-builds win the *unrefined* screen and lose after refinement, F21's honest-reference caveat made concrete |
| esc + rescue-all | plus: a hierarchical trial refined to worse than one-level runs the two-level search before the collapse | om3 / om4 `-d -N1` 7.975 / 7.983 → **6.8235 / 6.8617** (= `-2d -N1`); `-N10` bits identical, **+32% / +35% s** (five rescues per run, each a `-2d` solve the flat-first sibling already covers) |
| esc + rescue on the first trial only | the per-trial rescue gated to trial index 0 | same `-N1` result; `-N10` still +11% / +4.5% s on om3 / om4 for identical bits, and the om4 / om6 `-d --regularized -N10` winners moved +0.003% / +0.006% because the rescued trial 1 won the pre-repair selection over a trial whose repair landed lower |
| **esc + run-level rescue (shipped)** | after the trial loop, only when every trial collapsed to one module: one `optimizeTwoLevelStack()` on the first trial's engine seed, drawn as `columnarPartition` draws it, then the ordinary deep repair | `-N1` returns exactly what `-2d -N1` returns (om4: 7.230911814 → repaired 6.861724654); any run where a trial escaped is untouched in bits and time by construction |

The verification sweep of esc + rescue against the tip (om2–om8 `-d` at `-N1` / `-N10`, om4 / om8
`-2d`, wikispeedia, air30k plain and regularized, malaria, politicalblogs, netsci, powergrid,
science2001, ninetriangles, jazz, web-NotreDame `-N1` / `-N10`) is bit-identical everywhere the fix
does not fire. `-F` shares both changes (`optimizeFlexible`): om4 `-F -N1` 7.991 → 6.8675, science2001
and om8 `-F -N10` bit-identical. Shipped: esc + the run-level rescue (`maybeDeepRepairBest`, `flat_rescue_s` in `--timing-json`). What this does not do: make `-d`
≥ `-2d` per trial in general — the fine-blocks up-build still grows in the wrong basin on this family
(F42), the fix only stops the run from losing to it.

**#1042 — om5 E100000 `-2d --regularized`, traced rung by rung.** The aggregation from singletons
converges at **8.6098 with 88 modules, worse than one-level (7.9896)**; the leaf fine-tune takes it to
8.5965 and the coarsen/retune interleave to 7.9700 — one module holding 99% of the states and 87
crumbs. The detector's rung 0 regroups the 88 units into 42 at 7.9927 (accept → escalate); the
escalated ladder from the 9104 pass-1 blocks offers 714 groups (9.104, one leaf sweep 8.886, reject)
and 42 groups (8.627, reject), and stops. Four variants, none reaches the basin: keeping the detector's
42-group win instead of rolling it back — its fine-tune ends *above* one-level and the trial collapses
to 7.9896; judging every escalated rung by a leaf fine-tune to convergence — the 20-group proposals
converge at 8.48; link-only index rates (`COL_TELE_INDEX_RATE=0`) and a probe with teleportation
switched off — different groupings (124 / 42, 724 / 61 / 20), same 7.9675 at `-N10`. NMI against the
planted cover: final partition 0.017, aggregation optimum 0.023, the 42-group rung 0.003. **The
proposals are unrelated to the planted structure — a proposal problem, not a gate problem.**

**And it is not a columnar problem.** The object-oriented engine on the same row, `-2d --regularized
--seed 123`: **7.989613065 = one-level on 3 of 3 trials** (10 s each), where the columnar search at
least holds 7.9675; OO soft-seeded from the planted partition 7.745 against columnar's 7.735. Both
engines' greedy search lives in the giant-module basin; at om5 the planted structure is only 2.5% below
one-level under the regularized prior (om6 and up it is worse than one-level, F47 / F55), so every
intermediate merge on the way to it looks worse than one module. Closing #1042 needs a proposal the
map equation's own flow does not generate — a research question, not a parity fix — and the row stays
in the family as the marker of that boundary.

**F56 addendum — two ways to make the rescue cheaper, measured (same day).** Daniel asked for the
`-N1` cost of the rescue to be weighed rather than accepted. Two candidates on the experiment binary,
env-gated, arms interleaved, `-N1` rows as min of 3:

- **Seed the rescue's two-level search from the collapsed trial's pass-1 blocks** instead of
  restarting from singletons — rejected. The seeded pass-1 sweep still runs to convergence and the
  ladder, fine-tune and deep repair dominate, so no time moved (rescue 0.55 → 0.58 s on om3) while the
  answer stopped being `-2d -N1`'s: om4 `-d -N1` 6.8617 → **6.9546 (+1.35%)**, om3 +0.013%.
- **Abandon a build that starts worse than one module** (skip its refinement, let the trial fall to
  the one-level fallback, let the run-level rescue answer) — shipped, margin 0, gated by the fallback's
  own predicate. On the 17 healthy `-N10` rows it is bit-identical everywhere and removes the doomed
  trials' refinement: malaria −16%, air30k −11%, air30k reg −9%, om4 `-d` −24%, science2001 pref −28%
  in seconds. On the rescue rows at `-N1` it saves 5–26%. And it fires on rows the fallback never
  reached, because refinement had squeezed the doomed build under one-level without leaving the
  basin: om2 `-d --regularized -N1` 7.4886 → **6.9501 (−7.19%)**, om5 `-d -N1` 7.8123 → **6.8681
  (−12.09%)**, air30k `-N1` 5.4704 → 5.3935 (−1.41%), air30k reg `-N1` 5.6579 → 5.5914 (−1.18%). One
  row goes the other way: **malaria `-N1` 7.4920 → 7.5259 (+0.45%)**, where the refined doomed build
  (ratio 1.033) beat the flat answer; nothing in the build/one-level ratio separates it from om5
  (ratio 1.008, flat 12% better), so the rule ships as it is and malaria is the reported regression.
  Without the gate the preferred-modules objective broke (science2001 pref `-N1` 8.46 → 443 bits):
  under that bias every unrefined build looks far above "one-level" and the fallback that would catch
  the abandoned trial is off, so the trial returned its raw build. The gate is the fallback's
  predicate, `!preferModularSolution && preferredNumberOfModules == 0`.

**Where the `-N1` time goes** (`--timing-json` phases, min of 2), the rows Daniel asked about:

| row | old `-d -N1` | new `-d -N1` | `-2 -N1`, the answer now returned |
|---|---|---|---|
| om5 | 0.77 s, 7.8123 (4 levels, wrong basin) | 2.17 s = 0.29 abandoned attempt + 0.59 flat solve + 1.12 deep repair, 6.8681 | 1.90 s = 0.66 + 1.12 repair, 6.8681 |
| om2 reg | 0.48 s, 7.4886 | 1.02 s = 0.21 + 0.36 + 0.35, 6.9501 | 0.84 s, 6.9501 |
| air30k reg | 0.49 s, 5.6579 | 0.75 s = 0.24 + 0.32 + 0.05, 5.5914 | 0.57 s, 5.5914 |
| malaria | 0.37 s, 7.4920 | 0.42 s = 0.13 + 0.19 + 0.02, 7.5259 | 0.33 s, 7.5259 |

The large percentages are against a cheap run that returned a worse answer. Against `-2 -N1` the
rescued run costs 14–32% more, and that surcharge is the abandoned attempt (pass-1 sweep + two
up-builds), which cannot be skipped without knowing it is doomed before building it. Half of om5's new
time is the deep repair every `-2d -N1` pays, worth 5% in bits (om4: 7.2309 → 6.8617).

**F56 second addendum — the abandonment needs a sibling (same day).** Daniel rejected two of the
abandon rule's `-N1` outcomes: malaria `-C -N1` 7.4920 → 7.5259 (+0.45%, +10% s) and air30k `-N1`
5.4704 → 5.3935 / reg 5.6579 → 5.5914 — better bits, but a two-level answer where the old run had a
3-level hierarchy, at +75% / +47% s. The mechanism is the alternation itself: abandoning a doomed build
is free exactly when a flat-first sibling trial supplies the flat answer (every `-N10` row is
bit-identical and 13–46% cheaper in instructions), and the single hierarchical-first trial of a `-N1`
run has no sibling, so abandoning it forces the run-level rescue's flat answer even where refining the
build wins. The rule is therefore gated on `numTrials > 1` (trial 2 is flat-first): at `-N1` every row is
back to the old refined-build behaviour except the genuine collapses (om3 / om4 plain and `-F`, the
seven `-d --regularized` rows), which the run-level rescue still turns into the `-2d -N1` answer. Given
up with it: om5 `-d -N1` −12.1% and om2 `-d --regularized -N1` −7.2%, both of which came from forcing
the collapse. Re-checked on the final binary: malaria / air30k / air30k reg / web-NotreDame `-N1`
bit-identical to old at the old time, om4 `-d -N10` −23%, malaria `-N10` −17% in seconds. The
principled successor — abandon on the regroup *detector's* verdict for the doomed build's own
partition, which separates the om family (escalates) from malaria / air30k (quiet) without a trial
count — needs the detector lifted out of `optimizeTwoLevel`'s ladder closure, and is left for the
#1042 work where that closure is being touched anyway.

**F56 third addendum — where a rescued `-N1` run's time goes, and why one trial can beat ten
(2026-09-11).** Daniel read two things off the snapshot: om4 `-d -N1` 6.8617 in 2.16 s against `-d -N10`
6.8669 in 6.22 s (one trial better than ten, at a third of ten trials' time but three times a trial's),
and om5 `-d --regularized -N1` 3.41 s against 0.79 s per trial at `-N10`. Phase timings
(`--timing-json`, loaded machine, so read the shares not the seconds):

| run | trials | rescue (flat solve) | deep repair | result |
|---|--:|--:|--:|--:|
| om4 `-d -N1` | 0.85 (the collapsed hierarchical attempt) | 0.76 | 1.09 | 7.2309 → **6.8617** |
| om4 `-2d -N1` | 0.74 | — | 1.10 | 7.2309 → 6.8617 |
| om4 `-d -N10` | 6.71 (5 abandoned at ~0.33, 5 flat-first at ~0.98) | — | 0.82 | 6.8798 → 6.8669 |
| om5 reg `-d -N1` | 1.08 (collapsed attempt) | 0.48 | **2.78** | 7.96999 → 7.966995 |
| om5 reg `-2d -N1` | 0.52 | — | 2.88 | same |
| om5 reg `-d -N10` | 5.84 | — | 3.89 | 7.96957 → 7.965010 |

So a rescued `-N1` run costs exactly `-2d -N1` plus the failed hierarchical attempt (20–30% of it), and
`-2d -N1`'s cost is dominated by the once-per-run deep repair with fresh discovery: 1.1 s for −5.1% on
om4 (worth it), 2.8 s for −0.04% on om5 regularized (not). At `-N10` the same repair is paid once for
ten trials, which is why the per-trial mean looks cheap. The `-N1 < -N10` inversion is the two-level
pipeline's own: the winner is selected by *pre-repair* codelength and only it is repaired, and the
coarse 7.2309 partition repairs to 6.8617 while the finer 6.8798 winner repairs to 6.8669 — identical
in `-2d -N1` / `-2d -N10`, untouched by this PR, filed as **#1083** with the cost side (stop the fresh
discovery when its first round buys less than it costs). Both levers — a repair that earns its cost,
and a winner chosen after repair — belong to the `-2` pipeline and would lower every `-2 -N1` row, not
only the rescued ones.

### F57 — the rescued `-N1` rows paid for work the search had already done (2026-10-07)

Daniel rejected om5 `-d --regularized -N1` at 0.705 → 3.41 s for −0.28% in bits (F56 third
addendum), and with it both options offered there (ship #1081 with that cost, or hold it): the cost had
to come out, not be traded. Throwaway experiment binary at the PR tip `d8fa511c`, per-round timing
prints, env-gated arms, never committed. All `--seed 123`, `MODE=release OPENMP=0`, engine
`timing.total_s`; the sweep and the traces ran on a loaded machine, so read shares, not seconds.

**Where the 3.4 s went.** The deep repair was 2.37 s of it, all in its fresh split discovery: six
from-singletons derivations, each re-clustering the module that holds 49 663 of the 50 133 states, at
0.37–0.41 s apiece (about one trial each), for 0.0153%, 0.0003%, 0.0040%, 0.0048%, 0.0016% and 0% of
the codelength. The sub-cluster cache is keyed on the exact leaf set, and the leaf re-tune between
rounds moves a few states in or out of every module, so every round misses on every module and
re-derives ~the whole network. om6–om8 regularized the same (giant module 98.6–99.1% of the states,
3–7 derivations). The collapsed hierarchical attempt was the other waste: bottom 0.10 + builds 0.11 +
refinement 0.30 s, the refinement taking the doomed build 9.24 → 8.80 against one-level 7.99 — the
interior sweeps 9.24 → 9.11, the module coarsen the rest, and the trial collapsed anyway.

**Rejected, measured: re-cluster only modules that changed.** A structural re-draw guard — a module
whose leaf set is within 5% of the set it was last sub-clustered as keeps its earlier pieces — took the
om5–om8 regularized repairs to 0.45 s, but cost **malaria `-C -2 -N10` +0.281%, om2 `-d -N10` +0.353%,
om2 `-2d -N10` +0.213%, om2 `-2d -N1` +0.222% in bits**. On those networks the re-draws of nearly
unchanged modules are productive: malaria's rounds buy 0.52, 0.26, 0.057, 0.024, 0.14% (re-clustering
0.58–1.0 of the network each), om2's 0.13, 0.023, 0.056, 0.071%. How much a module changed does not
predict what re-deriving it buys; what the last derivation bought does.

**Shipped, three cuts, one principle (stop paying for what the search already knows):**

- **(a) When the search converged to a module of ≥ 95% of the states, that module is not
  sub-clustered** (`kWholeNetworkModuleShare`, decided once on the repair's seed:
  `m_seedHasWholeNetworkModule`). Re-deriving it repeats the whole-network search the trial already
  ran. The giant modules sit at 98.6–99.1%; the largest module on every other winner traced is ≤ 31%
  (om4 `-d -N1`'s 31% module is where its 4.6% repair gain comes from, and it is still re-derived), so
  the threshold has a wide margin on both sides. **The first version applied the share test to every
  module in every round and cost om3–om7 E50000 `--regularized -N10` +0.22–0.49% in bits** — the
  pre-snapshot sweep had run the regularized family at E100000 only, and the full snapshot caught it.
  Those winners are the one-level fallback: every trial collapsed, the run-level rescue did not beat
  one module, and the repair's top-down extraction from that single module is the only operator that
  leaves it (om3 E50000: 7.9697 → 7.9312). No search produced that module, so the premise of (a) does
  not hold; nor does it for the ~97% remainder the first extraction leaves (exempting only `K == 1`
  still cost om5 E50000 +0.086%). Deciding on the seed — more than one module, one of them ≥ 95% —
  makes the E50000 rows bit-identical to the PR tip and leaves the E100000 savings intact.
- **(b) A fresh derivation is repeated only while the last one bought at least 0.01% of the codelength
  per whole network of states it re-clustered** (`kFreshYieldPerNetwork`; cache misses only). This
  replaces the old "any gain > 1e-10" rule. Malaria's rounds sit at 0.04–0.5% per network, om2's
  productive ones ≥ 0.019%, om4's first 4.6%; the om5 regularized re-draws at 0.0003%. Near the threshold
  a round buys ≤ 0.01% either way (om2 `-2d -N10` r7/r8 0.007/0.009%), so the threshold's sensitivity is
  in seconds, not bits.
- **(c) The lone trial of a `-N1` run refines a doomed build's interior (`-F`: its bottom re-partition)
  and abandons it if that leaves it above one-level** (`setAbandonUnrecoveredBuild`, the `numTrials == 1`
  counterpart of F56's `setAbandonDoomedBuild`). The interior sweeps are what separate the regimes F56's
  second addendum could not separate with the unrefined ratio: malaria 8.49 → 7.52 against 8.22,
  air30k 6.55 → 5.75 against 6.21, air30k reg 7.07 → 5.99 against 6.33 (all recover, untouched), while
  om5 reg 9.24 → 9.11 against 7.99, om4 8.57 → 8.35 against 7.98, om2 reg 8.88 → 8.84 against 7.97
  (abandoned; the coarsen never brought one under). om5 plain `-d -N1` recovers in the interior
  (8.05 → 7.91 against 7.99) and keeps the old refined build; om2 / om8 plain start below one-level.

**Sweep, cuts off vs on, one env-gated binary, on the first version of (a)** (all memory-objective
`-N1` / `-N10` / `-2` rows, om2 E50000 and om3–om8 E100000 at both objectives, wikispeedia, `-F -N1`
om3 / om4, and every base `-N1` row, since (c) reaches any objective at `-N1`; *not* the E50000
regularized family, see (a)): **every healthy row bit-identical** — malaria,
air30k, air30k reg, air30k meta, multilayer, lazega, wikispeedia, web-NotreDame, science2001 (pref),
politicalblogs, netsci, powergrid, ninetriangles, jazz, and om2–om8 plain `-d -N1` (refined builds). The
rows that move are all repair rows, all within **+0.07% in bits** of the PR tip and all still far below
the old tip's one-module answer where they were rescued: worst om7 regularized `-N1` +0.0663%
(3.81 → 1.09 s), om8 regularized `-N1` +0.0587% (3.25 → 1.04 s), om6 / om8 regularized `-N10` +0.042%
/ +0.024% (−39% / −25% s), om2 `-2d -N10` +0.022% (−9% s), om5 `-d -N10` / `-2d -N10` +0.010% (−5% s);
om3 / om4 at +0.0001–0.0007%.

**Per-feature attribution** (same binary, arms interleaved, `-N1` min of 3; Δbits / Δs against the PR
tip):

| row | (a) giant module | (b) yield stop | (c) abandon after interior | all |
|---|---|---|---|---|
| om5 reg `-d -N1` | +0.0205% / −61% | +0.0105% / −46% | 0 / −4% | +0.0205% / −65% |
| om7 reg `-d -N1` | +0.0663% / −68% | +0.0280% / −39% | 0 / −9% | +0.0663% / −73% |
| om2 reg `-d -N1` | 0 / +1% | +0.0006% / −4% | 0 / −10% | +0.0006% / −17% |
| om3 `-d -N1` | 0 / 0% | +0.0007% / −8% | 0 / −16% | +0.0007% / −24% |
| om4 `-F -d -N1` | 0 / 0% | +0.0001% / −8% | 0 / −4% | +0.0001% / −12% |
| om2 `-2d -N1` | 0 / −1% | +0.0037% / −19% | 0 / −2% | +0.0037% / −19% |
| om5 reg `-2d -N1` | +0.0205% / −72% | +0.0105% / −52% | 0 / +1% | +0.0205% / −70% |
| om2 `-2d -N10` | 0 / −3% | +0.0221% / −10% | 0 / −2% | +0.0221% / −10% |
| om5 reg `-d -N10` | +0.0416% / −39% | +0.0370% / −30% | 0 / +1% | +0.0416% / −37% |
| om7 `-d -N10` | 0 / +2% | +0.0143% / −3% | 0 / 0% | +0.0143% / −5% |

(c) is zero by construction off `-N1` (the ±2% there is noise); (a) only fires on the giant-module
winners; (b) carries the rest. On the regularized om5–om8 rows (a) subsumes (b): once the giant module is
one piece, a fresh derivation re-clusters only the crumbs and costs nothing.

**Snapshot on the final binary** (md5 `10d2ec79`, one session against old `a02dc105`, rows in
`hier-gaps-ab-results.tsv`): against the PR's previous snapshot 57 rows move in bits, all on the overlapping
family, all by +0.0001% to +0.066%, every one with a lower new/old instruction ratio (−1% to −79%); no
unmoved row's ratio rises by more than 1% except the sub-millisecond multilayer example. Tests green in
all three configurations.

**What is left on a rescued `-N1` row** is the old run's cost plus one `-2d -N1` solve: the collapsed
attempt (now without its coarsen) and the rescue's two-level search, which is what makes `-d -N1` return
`-2d -N1`'s answer (#1041). Against old: om5 / om6 / om7 / om8 `-d --regularized -N1` **+65% / +25% / +39%
/ +6.8% in seconds for −0.26% / −0.14% / −0.52% / −0.14% in bits** (first version: +385% / +192% /
+412% / +241%), om2–om4 regularized +70–122% for −5.3 to −8.9%, om3 / om4 plain +88% / +191% for −14%.
The om5–om7 ratios are still poor, and the remaining cost is the rescue's own two-level search (~0.4 s
on om5) — no measured signal says before running it that it will land next to one-level. #1083 keeps its
selection half (the best-of-N winner is still chosen before the repair); its cost half is this entry.

### F58 — The om family after #1081: #1042 unchanged, and two `-N1` gaps nobody tracked (2026-10-08)

Asked whether #1042 is still an issue and whether it is the last thing wrong with the om family. Tip
`bc31f036`, a fresh `MODE=release OPENMP=0` build whose md5 `10d2ec79dcbc307890d4b4e550171c50` is the
#1081 snapshot's binary (no `src/` change since `d336c7a9`). One pass, 196 runs: all 14 om networks ×
plain / `--regularized` × free `-2d` / `-d` × `-N1` / `-N10`, plus planted (`-2d --no-infomap -c`) and
soft-seeded from planted (`-2d -c`, `-N1` and `-N10`), `-C --seed 123`, engine `timing.total_s`, batch
`om-census-1121` in `columnar-search-runs.tsv`. Load ~9: times are scale, not a comparison instrument.
"Reference" below is the lowest of planted and the two soft-seeded runs.

**#1042 is unchanged.** om5 E100000 `--regularized`: free `-2d -N10` 7.9681 (5.2 s), `-d -N10` 7.9683,
`-2d -N1` 7.9686 (0.9 s), against soft-seeded 7.7333 and planted 7.7918 — **+3.04% in bits** (3.0% when
filed). #1081's repair cut moved the free search +0.02% in bits for −20% / −71% in seconds at `-N10` /
`-N1`; the soft-seeded reference moved −0.02%.

**#1042's "om6 and om8 are not failures" no longer holds.** F47's soft seeds for them collapsed or sat
above the search; on this binary the soft-seeded `-2d -N10` beats the free search on five more
regularized rows, in the om5 direction and much smaller: om6 E100000 +0.27%, om2 E50000 +0.25%, om8
E100000 +0.18%, om4 E100000 +0.14%, om7 E100000 +0.13% in bits. om3 E100000 +0.07%, om2 E100000 +0.02%,
E50000 om3–om8 +0.00%. Plain E100000 sits +0.02–0.19% above its soft seed (om4 `-N1` beats `-N10`
there, #1083); plain E50000 `-d` is 9–26% below every two-level reference, the hierarchy being the
point of that regime (F55).

**Untracked gap 1 (#1121): `-d -N1` returns the refined wrong-basin build.** Against `-2d -N1` on the
same seed: om5 E100000 7.8123 / 6.8682 (**+13.75%**), om2 E50000 +8.20%, om6 +8.08%, om2 E100000
`--regularized` +7.74%, om2 E100000 +5.47%, om7 +4.40%, om8 +1.06% in bits, at 0.39–0.95 s against
0.62–2.20 s. These are the rows F56's second addendum gave back when the abandonment was gated to
`numTrials > 1`; the refined build sits under one-level, so neither the fallback nor the run-level
rescue fires. `-N10` is fine on all of them.

**Untracked gap 2 (#1122): E50000 `-d --regularized -N1` stays at one module** where `-2d -N1` finds
7–49: om3 +0.49%, om4 +0.48%, om6 +0.36%, om5 +0.25%, om7 +0.19%, om8 +0.04% in bits (0.47–0.60 s
against 0.88–1.54 s). #1081's contract — `-d -N1` on a collapsed run returns `-2d -N1`'s answer — was
only measured at E100000. Traced on om3 with `--timing-json`: `-2d -N1` is trial 0.24 s + deep repair
**1.01 s** (one module → 49, F57's top-down extraction from the one-level fallback); `-d -N1` is trial
0.26 s + `flat_rescue_s` 0.19 s + deep repair **0.013 s**. The rescue's two-level search only ties the
collapse, so it is not kept, and the repair is handed the hierarchical one-module tree, not the flat
one-module stack it extracts from.

Open on the family after this entry: #1042 (proposal problem), #1121, #1122, #1120 (rescue cost at
`-N1`), #1083 (best-of-N chosen before the repair).

### F59 — The `-N1` gaps of F58: the rescue repeated only its pass 1 (#1120), a one-module repair seed is extracted at block granularity (#1122's cost), and `-N1` keeps no flat basin (#1121) (2026-10-08)

Throwaway experiment binaries at `625762de` (= tip `bc31f036` + docs), env-gated arms and phase
timers, never committed; production commits `df2f13ce` and `740c3dbb`. All `--seed 123`, `MODE=release
OPENMP=0`, engine `timing.total_s`; load 7–14 throughout, so instructions retired carry the A/Bs.

**#1120 — where the rescue's 0.45 s goes** (om5 / om6 / om7 / om4 E100000 `-d --regularized -N1`,
phase timers inside `optimizeTwoLevel`): pass 1 0.10–0.13 s, aggregation passes 0.13–0.15, descending
repair 0.01, detector 0.001, escalated ladder 0.13–0.14, leaf fine-tune 0.04–0.05, coarsen ↔ retune
0.002–0.02. The escalated ladder buys nothing on om5–om7 regularized, but it carries om2 / om4's 4.9%
leaf test (F49) and no signal says beforehand which row it is on, so it stays. **Pass 1 is the only
work the rescue repeats:** it runs on trial 0's seed and leaf network, so its leaf sweep is the
collapsed trial's own, bit for bit. Cut (`df2f13ce`): the lone trial keeps what its leaf pass left (the
assignment and the module aggregates the consolidation reads — seven O(n) copies) and the rescue adopts
it (`adoptPass1State`, seed- and size-checked) and starts at the first aggregation pass. Bit-identical
on all 24 rows measured (interleaved min of 3): rescued rows −2.5 to −18.6% in seconds, −2.5 to −10.7% in
instructions (om5–om8 regularized −7 to −12% s); healthy `-N1` rows within ±0.13% in instructions.

**#1122 — the one-liner and what it costs.** Raising the escalation flag from the rescue whether or not
it is kept makes `-d -N1` return `-2d -N1`'s partition on the six E50000 `--regularized` rows (−0.04 to
−0.48% in bits) — at +106 to +205% in seconds, the deep repair's top-down extraction from the one-level
fallback, which `-2d -N1` already paid. Profiled (`sample`: `subClusterUnits` 73% of the repair): every
fresh derivation was a from-singletons aggregation over 99–100% of the states, 0.17–0.2 s each — as much
as the trial — and what each extracted were tight groups of 3–23 states (om3: 48 around one module of
35 001), much finer than the aggregated pieces (~95 / 27 / 12 states on om3 / om5 / om8). The
aggregation passes, two thirds of a derivation, built pieces that swallowed those groups, and each
re-draw exposed a few by chance: om3 5 derivations buying 0.334 / 0.011 / 0.015 / 0.020 / 0%, om5 7.
**Cut (`740c3dbb`): on a one-module seed the fresh derivation stops at its pass-1 building blocks, and
a round must buy 5e-4 of the codelength per network re-clustered (`kFreshYieldOneModule`) instead of
1e-4** — block derivations are cheap and the later ones buy 0.005–0.03%, so the old bar ran 4–7 of them.
Against the tip on the six rows: `-2d -N1` −0.08 to −0.25% in bits **and** −18 to −46% in seconds,
`-2d -N10` −0.08 to −0.25% and −3 to −20%. With the 1e-4 bar the bits were 0.02–0.07% better but om8
`-2d -N1` +7% in seconds; the 5e-4 bar wins on both axes on every row. Rejected: pass-1 blocks as an
extra source beside the aggregated pieces on every seed (om8 repair 0.44 → 0.93 s, and it reaches every
guard row); blocks only for re-derivations (slower than the cut everywhere); one block derivation and
stop (om3 +0.11%, om4 +0.16% in bits against the tip — breaches the 0.1% rule). Every repair whose seed
has more than one module is untouched by construction (guard rows bit-identical, ±0% instructions).
**The one-liner itself is not committed:** on top of the cut it costs `-d -N1` +61 to +80% in seconds
for −0.20 to −0.66% in bits, which the trade-off rule does not clear on its own; it is measured as a
third arm in the snapshot and left as a decision.

**#1121 — no cheap verdict.** Giving the lone `-N1` trial the flat-first probe, completing the flat
pipeline only when the probe's regroup detector escalates (base networks excluded: without a
module-move correction there is no detector), closes the gap: om5 `-d -N1` −12.09%, om6 −7.47%, om2
E50000 −7.58%, om2 `--regularized` −7.19%, om2 −5.19%, om7 −4.21%, om8 −1.05% in bits for +57 to +274% in
seconds (they now pay what `-2d -N1` pays), `-F` om5 / om8 −11.9 / −1.8%, the rescued rows bit-identical
and −16 to −24% in seconds, lazega −0.109%. But healthy memory / metadata `-N1` rows pay the probe's
aggregation for nothing: air30k +30%, air30k reg +25%, air30k meta +34%, wikispeedia +25%, malaria +8% in
seconds (+24 to +36% / +5.7% in instructions). Six cheaper stand-ins were measured on the trial's own
state; none separates the om rows from air30k:

| signal | om (#1121 rows) | healthy memory / metadata |
|---|---|---|
| unrefined build / one-level | 0.895 – 1.244 | 0.726 – 1.118 (malaria doomed at 1.033, om5 at 1.008) |
| refined hierarchy / one-level | 0.872 – 0.978 | 0.465 – 0.911 (air30k 0.880, om8 0.872) |
| pass-1 codelength / one-level | 1.034 – 1.381 | 0.503 – 1.234 (malaria 1.041, om8 1.051) |
| leaves per pass-1 block | 4.3 – 6.0 | 5.2 – 9.7 (air30k reg 5.9, om2 reg 6.0) |
| detector rung 0 at module granularity, refined bottom: gain over the bottom | +0.55 to +15.9% (om2, om2 reg: probe finds 1 group) | −2.4 to −5.1%, but air30k meta +2.3% and om E50000 plain +12 / +23% |
| same, regrouped candidate / refined hierarchy | om5 0.927, om6 1.002, om7 1.023, om8 1.061, om2 E50000 1.067 | 1.034 – 1.052 |

The module-granularity detector also costs ~3% of an air30k `-N1` trial (its aggregation of the leaf
network), so even the one row it separates (om5) would not come free. One reading looked like a fourth
mechanism and was not: om2 `--regularized`'s refined bottom flattened scored 0.958 of the hierarchy —
measured before the deep repair and the dissolve; the shipped tree's flattened bottom scores 7.4888
against 7.4886. For reference, the object-oriented `-d -N1` on the same rows: om5 7.9892 (one module),
om6 7.2657, om8 6.8261, om2 E50000 7.1110, om2 `--regularized` 6.9513, at 10–20× the time — it is not a
parity target either. Resolution, per Daniel's fallback: `-N1` stays one hierarchical-first trial and the
flat basin is searched from `-N2` (trial 2 is flat-first); the alternation site in `InfomapBase.cpp` says
so, and #1121 closes as a property of `-N1`.

### F60 — #1122's one-liner as its own PR: it reaches exactly six rows, and its cost is the price of `-2d -N1` parity at `-N1` (2026-10-08)

Measured on its own, against tip `14379b34` (#1124 merged): old md5 `1b8e5723` (the #1124 session's new
binary, reproduced bit for bit on 177/177 rows), new md5 `4586def7`. One session, 720 runs plus three
re-measured rows; driver `columnar_wip/bench-1122.py`, rows `columnar_wip/1122-ab-results.tsv`.

**Reach, from the code and then measured.** `m_columnarRegroupEscalated` has one reader, the repair gate
`freshDiscovery = m_numTrials > 1 || m_columnarRegroupEscalated`, and the rescue runs only when every
trial of a hierarchical run collapsed. The line therefore cannot reach `-N10` (fresh discovery is already
on), `-2` (no rescue), a `-N1` run that did not collapse, or one whose rescue wins (those raised the signal
before). What is left is a collapsed lone trial whose rescue ties and escalates. In the session that is
exactly om3–om8 E50000 `-d --regularized -N1`; the other 171 rows are bit-identical, with instructions
within −0.20% to +0.32% on every row of 10 ms or more. The 51 bit-identical cells that read >1% slower
in seconds are noise at load 6–13; the three largest re-measured from +9 to +11% down to −2.2% to +1.7%.

**Parity.** On all six rows `-d -N1` now returns `-2d -N1`'s codelength and partition bit for bit, at
1.06–1.20× its time. The time over `-2d -N1` is the collapsed hierarchical trial, which `-N1` runs by
design (#1121, F59).

**Cost.** −0.20% to −0.66% in bits for +66% to +102% in seconds (+68% to +98% in instructions; +0.28 to
+0.42 s on 0.4 s runs). F59's third arm read +48% to +83% because it was quoted against the pre-#1124
tip, whose `-d -N1` still re-swept pass 1; against #1124's binary that same session reads +71% to +107%,
consistent with this one.
There is no cheaper route to the same partition at `-N1`: it needs the repair (the gap) after the
hierarchical trial (skipping that is #1121's probe, +25–34% on healthy rows). Opened as a PR for Daniel's
decision under the marginal-trade rule, not as a default.

### F61 — #1042 has a fix, the plain objective's partition, and no affordable way to run it (2026-10-09)

Base: tip `7fd37a62` (#1125 merged, Daniel's go after F60: its cost lands only on runs that would
otherwise return one module). Everything below is from env-gated experiment binaries, never committed;
`-C --regularized --seed 123`, instructions retired as the time axis (load 7–11 throughout).

**The missing candidate.** F56 found #1042 to be a proposal problem that both engines share: the
regularized merge snowballs into one module holding 97–99% of the flow. That happens whatever the trial
shape, because om5 `-2d --regularized` starts two-level on all ten trials and all ten end at 7.968. The
plain objective does not snowball. Plain `-2d` on om5 reaches 6.8682. Scored under `--regularized`, that
partition is 7.7619, below both the free search (7.9686) and the planted partition (7.7918). A
`-c`-seeded regularized search from it reaches 7.7388, within 0.05% of the planted soft seed's 7.7351.
In the engine the same thing needs no second flow calculation: a `ColumnarTwoLevel` set up as usual but
with `setRecordedTeleportation(false)` runs `optimizeTwoLevelStack()` on the run's own regularized flow,
and `optimizeFromSeed` refines the result under the regularized objective. That takes om5 to
7.7445–7.7453 (−2.8% in bits) in `-2d` and `-d`, at `-N1`, `-N2` and `-N10`. As a replacement for the
search it fails: the plain partition collapses to one module on om7 and om8 E100000 and om3–om8 E50000
(+0.14% to +0.66% in bits). So it can only be a candidate, kept when it wins.

**Where the cost is.** On om5 / om7 E100000 the plain build spends 15–20% of its time in pass 1, 25–36%
in aggregation (which stalls fragmented at 2431 / 3240 modules), 41–45% in the plain regroup probe
ladder (which reaches 61 / 144 modules; this is where the win comes from), and 8% in fine-tune. Builds
that skip the ladder (pass 1 only, two aggregation passes) never win: om5 refines to 8.87. Capping the
fine-tune at one round loses nothing. The floor is pass 1 plus the ladder, about half an `-N1` run,
which on om E100000 is more than a whole regularized trial (0.53–0.63 s).

**Design A: a post-trial candidate**, once per run after the rescue:

- Ungated, it costs +55% to +191% in instructions at `-N1` and +11% to +37% at `-N10`, on every
  `--regularized` run.
- The candidate's own score separates wins from losses with a wide margin (≤ one-level × 1.0006 on every
  win, ≥ × 1.015 on every loss), but that score only exists after the build. So it can skip the refine,
  never the build.
- A free gate exists: a snowballed winner, i.e. top module ≥ 90% of the flow and the run still below
  one-level (share 0.966–0.975 against ≤ 0.23 everywhere else). It isolates om5–om8 E100000, and other
  rows then pay +0.14% to +0.65% in instructions (instrumentation included).
- Within that family nothing free separates om5 / om6 (wins) from om7 / om8 (no gain, +89% / +94% in
  instructions at `-N1`). Pre-repair ÷ one-level overlaps (0.9975 / 0.9987 against 0.9949 / 0.9986), and
  so do the trial's probe gains. Only the raw top-module count splits them (88 / 104 against 166 / 214),
  and a raw count is not a gate that carries to other networks.
- Comparing the candidate after the deep repair, instead of swapping it in before, removed the
  narrow-margin regressions (< 0.1% in bits) that the pre-repair comparison caused on om3 / om4 E100000
  and air30k.

**Design B: a trial slot** (Daniel's pick). Trial index 1 of a `--regularized` run with N ≥ 2 starts from
the plain partition. In `-d` it does a flat refine and then continues as the flat-first trial; rebuilding
a hierarchy instead (`optimizeFromSeed(false)`) cost +9 to +17 points more for the same bits. Chosen by
index only, so serial and `--parallel-trials` agree (om5 7.744545136 everywhere).

- om5 is fixed at `-N2` and `-N10` in both modes.
- It does not replace work. The build outweighs the trial it displaces, and a rejected candidate still
  has to run the standard trial 1. Every `--regularized` row at N ≥ 2 pays +24% to +96% in instructions
  at `-N2` and +4% to +23% at `-N10` (air30k +14–17% / +4–5%, om5 itself +13% at `-N10`).
- om3 E100000 `-d -N2` (+0.03%) and om2 E50000 (+0.02%) lose bits, inferred to be because the standard
  trial 1 that the slot replaced was their best.

**Resolution, per Daniel's fallback for B: #1042 closed as documented.** The fix is known and measured,
but it costs at least one regularized trial on every run it might help, and no signal available before
the build tells om5 from om7. What would reopen it:

- a plain build at a small fraction of a trial. Running the probe ladder straight on the pass-1 blocks
  saves only ~30% of the build, not enough on its own;
- or a free signal that separates om5 / om6 from om7 / om8;
- or an opt-in quality flag, which the trade-off rule allows and which was not built.

The experiment diffs (post-trial candidate, trial slot) were saved outside the repo; the mechanism above
is enough to rebuild either.

**F61 addendum — every number above was measured on a double-counted objective (2026-10-13, F68).**
The columnar search counted recorded teleportation twice in its move and merge decisions (F68);
reported codelengths were right, the search's steering was not. Two conclusions change. The plain
objective's partition is not the only route to om5's basin: with the objective corrected, the regroup
ladder already proposes the structure (a 70-module rung), and it was the block-granularity comparison
that dropped it. A leaf tune of that rung, run only after a collapse, keeps it for the cost of one
fine-tune instead of a plain build. And the "free signal that separates om5 / om6 from om7 / om8" that
this finding asked for exists once the objective is right: the candidate's block-level gap to the tuned
collapse (every win 0.34–4.57%, every loss 6.19–12.99%, 98 comparisons).

### F62 — #1083 is noise in where the repair lands, not a selection bug (2026-10-09)

A logging-only experiment binary (tip `7fd37a62`, md5 `4586def7…`) deep-repaired and dissolved EVERY
trial of 84 `-N10 --seed 123` rows without changing the output: the base set with and without `-2`, and
om2–om8 × E100000 / E50000 × `-2d` / `-d` × plain / `--regularized`. With the gate off it reproduced the
tip, and "winner ∪ best-deep-if-flat, then dissolve" reproduced every row's actual final.

**Regret from repair path dependence.** 28 of 84 rows end above what their best trial would have
repaired to: 0.0015% to 0.158% in bits, 0.93% summed. The largest are om2 E50000 `-2d` 0.158%, om4
E100000 `-2d` 0.105%, om8 E100000 `-d --regularized` 0.101%, om4 E50000 `-d` 0.081% and malaria `-2`
0.068%. They are all `-2` rows or om `-d` rows with flat winners. The hierarchical winners of malaria,
air30k (×3), wikispeedia and lazega have none.

**Why it is noise, not selection.** The repair is a much stronger search than the trials. On om4 the ten
trials spread 10% before repair, and all ten repair into a 0.13% band (6.8597–6.8686). The best-repairing
trial is never the pre-repair winner, and it ranks anywhere from 2 to 9 before repair. Rank-to-rank
correlation of pre-repair L with repaired L has a median of 0.55, and with the repair gain a median of
0.52: worse trials gain more, which cancels the ranking. Top-module count predicts nothing (median
0.01). `-N1` beating `-N10` on om4 (#1083's report) is one draw from that band landing low.

**Cost of fixing.** One repair is a median 8.2% of a `-N10` run (1–25%; om2 E50000 `-2d` 25%).

| rule | regret left (sum / max, % in bits) | repairs per run | extra time at `-N10`, mean / max |
|---|---|---|---|
| tip (winner, plus the best deep trial when the winner is flat) | 0.93 / 0.158 | 1.07 | 0 |
| top-2 | 0.49 / 0.100 | 2.07 | +8.9% / +49% |
| top-2 + a collapsed trial | 0.37 / 0.079 | 2.29 | +10.9% / +58% |
| top-3 | 0.41 / 0.100 | 3.07 | +17.7% / +75% |
| winner + coarsest trial | 0.60 / 0.081 | 1.78 | +5.6% / +37% |
| top-5 | 0.30 / 0.100 | 5.06 | +34.8% / +110% |
| all ten | 0 | 10 | +78% / +246% |

Every rule pays a non-marginal time cost for at most 0.16% in bits. **Resolution (Daniel): #1083 closed
as documented.** Not pursued: top-k behind an opt-in quality flag, and a redesign that makes the trials
cheaper and spends the savings on a second repair. The data suggests the latter is where any real fix
lives, because the trials' differences mostly vanish under the repair.

**A second mechanism, filed as #1127.** On two base-objective rows the regret comes from the terminal
dissolve, not the repair (the repair is a no-op on every base row): another trial's tree dissolves lower
than the winner's. netsci `-N10` 4.048858 → 4.023567 (−0.63% in bits) and powergrid 4.717760 → 4.712392
(−0.11%), both from the pre-dissolve rank-2 trial. Dissolving the top-2 trees captures both for +1.3% /
+1.4% in seconds on those rows. Dissolving all ten costs up to +19% in seconds (web-NotreDame, no gain).

### F63 — The terminal dissolve reaches the runner-up trial's tree, priced on each trial's own stack (#1127) (2026-10-09)

Found in F62's every-trial data: on the base objective the deep repair is a no-op, so the pre-repair
selection alone decides which tree the terminal dissolve (#1074) gets. On netsci and powergrid `-N10` the
second-best trial's tree dissolves lower than the winner's: 4.0236 against 4.0489 (−0.63% in bits) and
4.7124 against 4.7178 (−0.11%).

**Pricing makes it nearly free.** `dissolveUnprofitableLevels(true)` runs only the pass's gain
accounting. It does not score the stack, build a ragged result or write anything that outlives the call
(`totalGain` moves only with `numDissolved`, so the normal path is unchanged). Each trial of a
multi-trial hierarchical run calls it on its own stack while that stack exists: ~29 ms over ten trials on
web-NotreDame. The non-winning trial with the lowest priced reach keeps its tree, which is copied only
while that reach could still beat the best. When the repair left the winner alone and the runner-up
reaches lower, the runner-up is dissolved instead of the winner, so there is one dissolve either way.
When the repair moved the winner, the runner-up is dissolved after it, if its reach beats the repaired
winner.

**Alternatives measured and rejected** (separate session, min of 2, instructions):

- Ungated, the runner-up chosen by pre-repair L: the same three gains, but +1.93% / +2.01% on netsci /
  powergrid, and up to +1.01% on rows that gain nothing.
- A cheap upper bound on the dissolve's saving (the intermediate modules' codebook terms) as the gate:
  6–29× the true saving, so it skipped nothing.
- Exact pricing with two dissolves: +2.2% on the gaining rows.
- Shipped: +0.73% / +0.41% / +1.29% on the gaining rows, at most +0.55% (median +0.10%) on the rest.

**Snapshot session** (old tip `b478b244` md5 `4586def7`, new `c37d7436` md5 `54c8b6b2`, 720 runs at load
13–18): three rows move, netsci −0.62% (+0.66% in instructions), powergrid −0.11% (+0.37%), om4 E50000
`-d -N10` −0.060% (+1.35%). The last is the post-repair block alone; without it the row gains nothing for
+0.30%. The 43 other rows the change runs on are bit-identical at −0.24% to +0.54% in instructions,
median +0.13%; the 116 it cannot reach sit at a median 0.00%. The five largest seconds readings (+14% to
+67%, two on `-2` rows the change cannot reach) re-measured at −1.0% to +2.0%. `-N1` never runs it. Serial
and `--parallel-trials` agree on all three moved rows.

### F64 — The benchmark inputs come from a manifest anyone can fetch; web-NotreDame, air30k and five om networks change (2026-10-10)

Until now every input of the benchmark set was a local file under `networks/` (a symlink to one
machine's data directory), so nobody else could refresh the snapshot. Now
`columnar_wip/benchmark-networks.toml` names a source for each input, and
`columnar_wip/fetch-benchmark-networks.py` writes all of them to `networks/columnar-benchmark/` and
checks each one against `columnar_wip/benchmark-networks.sha256`.

**Sources.**
- **Public repositories, through the `mapequation-networks` package:**
  - jazz, powergrid, lazega and malaria from netzschleuder;
  - web-NotreDame from SNAP;
  - wikispeedia from `networks.paths`;
  - air30k rebuilt from the BTS DB1B coupons.
- **The package's generator:** the om family, `generate.overlapping_memory_benchmark`
  (mapequation/networks#13, merged; the package is pinned at its main-branch commit `0e3646e`).
- **`mapequation/networks-store`:** netscicoauthor2010, politicalblogs and science2001, which have no
  public source and no recorded provenance.

**What checking each local file against its source found.**

- **web-NotreDame.net was a DAG.** It was SNAP with self-loops dropped, reciprocal arcs merged to
  weight 2 and every edge oriented from low to high id. So `-d` ran a network with no directed cycle,
  and no flag reproduces that orientation. On SNAP, `--no-self-links` gives 6.362 bits / 528 top
  modules at `-C -N1`, against the DAG's 5.556 / 5. The only match is undirected: SNAP undirected
  `--no-self-links` has the DAG's one-level codelength (16.02446292). The row now runs the SNAP file
  as distributed, with `-d`.
- **politicalblogs.net is a network of Swedish blogs** (1 046 nodes, party tags in the labels), not
  Adamic–Glance's `polblogs`.
- **air30k.net comes from Rosvall et al. 2014.** Supplementary Note 1 describes it: DB1B, 2011 Q1–Q3,
  19 415 369 itineraries between 464 airports.
  - It is exactly that paper's 464-airport trigram file with the self-memory `i i j` trigrams dropped,
    restricted to the 183 airports in its `*Vertices`.
  - No passenger threshold reproduces those 183: legs in, out or both, itinerary origins and transfers
    all fail.
  - Rebuilding the trigrams from DB1B (`networks.paths` `db1b-coupon` 2011 Q1–Q3, weighted by
    passengers) reproduces the totals to 0.0005%. But 5 786 of the 264 989 air30k links differ, moving
    0.11% of the weight. Open-jaw gaps are not the cause (the coupons have none).
  - The paper's file stays in networks-store as `memory/air2011/air30k.net`.
  - The benchmark now uses the rebuild, on the same 183 airports (`columnar_wip/air30k-airports.tsv`),
    written in the original file's layout. Written that way, the paper's trigrams reproduce the
    original file byte for byte.
  - Against the original at `-C -N10 --seed 123`, the rebuild is within 0.1% in bits, and its
    partitions are as close to the original's as two seeds of the same network are to each other. That
    keeps its role as the control the om probes are compared with.

    | config | bits original → rebuild | top | `total_s` | AMI original vs rebuild (seed 123, 456) | AMI seed 123 vs 456 (original, rebuild) |
    |---|---|---|---|---|---|
    | default | 5.392285 → 5.393235 (+0.018%) | 257 → 260 | 3.45 → 3.46 s | 0.972, 0.978 | 0.982, 0.974 |
    | `-d --regularized` | 5.574537 → 5.578853 (+0.077%) | 228 → 225 | 3.78 → 3.78 s | 0.877, 0.903 | 0.939, 0.846 |
    | `--meta-data` | 7.421664 → 7.414541 (−0.096%) | 2135 → 2238 | 9.48 → 9.13 s | 0.865, 0.874 | 0.853, 0.878 |

- **The om family.** The generator is now in the networks package. It draws the original script's
  random numbers in the original's order.
  - **The nine seeded files are the same networks.** One-level and planted codelengths are identical
    under both objectives.
  - **The file layout does not matter.** States are now numbered in planting order and the files carry
    a header. In the snapshot session all 71 configurations on those nine are bit-identical, old file
    against new, at −1.36% to +0.19% in instructions (median +0.01%).
  - **The five unseeded files are replaced by seed 1:** om2 E50000 and om4 / om5 / om6 / om8 E100000.
    #1042's mode survives on the new om5 E100000: `--regularized` search ends +1.89% in bits above the
    planted partition (+2.26% on the old draw). #1041's om8 E100000 `-d` gap does not appear on the new
    draw: `-d` reaches 6.872783 bits, `-2d` 6.873357. On every row `-d` is below `-2d` or within
    0.02% of it.
  - **One new single-trial outlier:** om2 E50000 `--regularized -N1` stops at 7.930 bits on seed 123, near
    one-level (7.959), against 7.549 on the old draw.
    - Seeds 456, 7, 11 and 99 reach 7.532–7.539 bits.
    - OO returns one-level on all five seeds.
    - So it is one trial's luck, not a columnar gap. `-N10` reaches 7.535 bits.
- **jazz, powergrid, malaria and lazega are the same networks** with other node ids or line orders.
  - lazega is reproduced byte for byte.
  - malaria is reproduced up to line order and gives the same bits on every configuration.
  - jazz is 0-based and in another line order; powergrid is relabelled. Both search differently, like
    another seed:
    - jazz: identical on 2 of 3 configurations; `-N1` −0.045% in bits.
    - powergrid: `-N1` −0.021%, `-C` +0.014% and `-C -2` −0.043% in bits. The `-C -2` row is +2.2% in
      seconds at +1.20% in instructions, as the minimum of 4.

**What the rebuilt inputs exposed.** Two findings come from running the engines on the new inputs.
Both are filed rather than fixed here.
- **#1134:** OO `air30k (meta)` `-N1 --seed 123` on the rebuild did not finish.
  - It was killed after 9 h 25 min and 376 T instructions.
  - Seeds 456 and 7 finish in 10 s and 6 s, and the original file finishes in 6 s on the same binary.
  - `sample` puts it in the OO super-module tune loop (`partition → coarseTune → partition →
    findTopModulesRepeatedly`) with `MetaMapEquation`. A `-vvv` run shows non-monotone codelengths
    across tune iterations of about 20 s each.
  - SIGTERM, which Infomap handles as a cooperative cancel, did not end it; it needed SIGKILL.
  - That code is shared, so the fix goes to master.
- **#1135:** columnar `-d --regularized -N10` on the rebuild ends 0.09–0.14% in bits above OO on three
  seeds, and 0.145% above its own `-2d` run.
  - On the original file the hierarchical run was 0.054% above `-2d` and 0.07% below OO.
  - So the hierarchical-above-two-level gap was already there; the rebuild amplifies it past both
    references.

**Snapshot session (2026-10-10, load 5–14).** One binary, `c9ce210b` (md5 `54c8b6b2…`), the #1128
snapshot's new one. Every row whose input changed ran old file against fetched file, interleaved:
630 columnar runs over 166 configurations, plus the 13 OO rows of the two OO tables on the new input.
Driver: `columnar_wip/bench-inputs.py`; rows: `columnar_wip/inputs-ab-results.tsv`.
- **The old-file column reproduces #1128's new column** in bits, top modules and levels on all 152
  configurations (305 runs, every rep).
- **Rows on byte-identical inputs** are carried from #1128's session as both arms
  (`columnar_wip/combine-inputs-snapshot.py` writes `columnar_wip/inputs-snapshot.tsv`).
- **76 configurations move**, all on changed inputs. **76 are bit-identical:** the nine seeded om
  networks (71), malaria (3) and jazz (2).
- **A driver bug, caught by the completeness check:** the first pass scheduled only configurations with
  exactly 1 or 3 reps in #1127's TSV. It skipped the four `-N10` rows #1127 had re-measured as 4 reps,
  so those ran in a second pass.
- **Two time outliers were re-measured** as the minimum of 4: powergrid `-C -2` went from +58.6% to
  +2.2% in seconds, and om4 E50000 `-2d --regularized -N10` from +11.1% to +1.3%.

**Lesson.** Checking each local file against its source is what found the DAG, the Swedish blogs and
the unseeded om files. Each had been a silent property of one machine's data directory for months.
Pinning bytes (sha256) instead of names makes the next such drift a loud failure of the fetch script,
not a quiet change in the numbers.

### F65 — Every benchmark input comes from the networks package: netscience, polblogs and word_assoc replace the three store files (2026-10-10)

F64 left three inputs in `mapequation/networks-store` because they have no public source. The aim is
one source for every input, and the networks package means to be complete, so those three are
replaced by networks the package already has. Two of them should not have been public in any case:
- **science2001** is derived from Journal Citation Reports, which is licensed data.
- **politicalblogs** labels named Swedish bloggers with their party.

Both were purged from the store's history (store `8aac7a9`). GitHub still serves the old commits by
SHA until GitHub Support removes them.

**The replacements, and what each one keeps.** All at `-C -N10`, seed 123, on `c9ce210b`, with OO as
the reference.

| replaced | by | bits · time | top / levels | columnar vs OO |
|---|---|---|---|---|
| netscicoauthor2010 | netzschleuder `netscience` | 3.363918 · 0.066 s | 278 / 4 | −0.018% |
| politicalblogs | netzschleuder `polblogs` (Adamic–Glance), `-d` | 7.592773 · 0.082 s | 91 / 2 | −0.006% |
| science2001 | netzschleuder `word_assoc`, `-d` | 11.432785 · 4.19 s | 762 / 2 | +0.069% |
| science2001 (pref.) | `word_assoc -d --preferred-number-of-modules 25` | 11.734809 · 4.70 s | 25 / 2 | +0.91% (#1068) |

- **netscience is not a fuller netscicoauthor2010.**
  - It is the 2006 dataset. 422 of the 546 distinct names in the 2010 file (last name plus first
    initial) appear in it, and 124 do not (Backstrom, Axelsson, …). So the 2010 file is a later
    compilation, not a subset.
  - It takes the same role, an undirected weighted co-authorship network, and adds one the set
    lacked: a network in many pieces, 396 components with the largest holding 24% of the nodes.
  - Infomap reads 1 461 nodes, because the 128 isolated authors drop out of a link list.
- **politicalblogs exposed two bugs** through one property: F15 (a negative best codelength from
  two-level materialization) and F33 (the leaf-network terms of #831, diagnosed from its −7.598 leaf
  term). It was the set's only directed first-order network whose optimum is two-level. polblogs has
  the same property (91 top modules, 2 levels) and costs 0.08 s per run.
- **word_assoc was chosen among five directed, weighted, public candidates of 3k–30k nodes.**
  Measured the same way:

  | candidate | bits · time | top / levels | columnar vs OO |
  |---|---|---|---|
  | foldoc | 8.687909 · 1.42 s | 826 / 2 | −0.245% |
  | dblp_cite (unweighted) | 9.356530 · 0.94 s | 283 / 3 | −0.097% |
  | advogato | 7.339424 · 0.69 s | 1445 / 3 | +0.079% |
  | word_assoc | 11.432785 · 4.16 s | 762 / 2 | +0.069% |
  | fly_larva | 9.565415 · 0.67 s | 10 / 3 | +0.036% |

  - word_assoc keeps what science2001 gave the set: directed, weighted, multi-second runs and many
    top modules, so the preferred-modules bias toward 25 has work to do. It also adds a live gap to
    OO for #832.
  - It ends at two levels where science2001 ended at three.
  - elec and chess were excluded: their weights are signed.
- **The preferred-modules row** stays above OO in bits, as on science2001 (+3.74%), now by +0.91%.
  Both engines reach 25 top modules. The difference is where each charges the term (#1068), not
  the search.

**Second pass.** Same binary and driver (`columnar_wip/bench-inputs.py`, `RENAMED`), old file
against new network, under the new label, at load about 5. 48 columnar runs and the 8 OO rows.
- The old-file arm reproduces #1128 on all 12 paired configurations (20 runs).
- Every paired configuration moves, as two different networks must.
- `columnar_wip/benchmark-networks.toml` no longer has a store recipe. Every input is fetched
  through the package.
- The three new files rebuild byte-identical to their pins from an empty directory.

### F66 — Every om search gets its planted control, and om labels name N and E (2026-10-12)

**What was wrong.** Pairing was broken both ways in the snapshot's overlapping-family table. Daniel
caught it on om5: the `-2d --regularized` search read 7.97 bits with no planted row to say whether that
was good.
- **Regularized:** the table had `--regularized` searches on all fourteen networks but no regularized
  planted row anywhere. The control existed only in `benchmark-networks.md` (F64's planted-vs-search
  tables).
- **Plain:** it had a plain planted row on seven networks and no plain search next to any of them.
  Those searches lived in the `-C`, `-C -2` and `-C -N1` tables under other labels.

A search without its control cannot say whether it reached the partition the generator planted. That
is the one codelength baseline the family has that does not depend on another search.

**What changed.** No engine code and no input changes; the binary is the tip `501f523a`, md5
`54c8b6b2…`, which is #1136's file.
- **The family table is a grid:** 14 networks × {plain, `--regularized`} × {planted, `-2d -N10`,
  `-2d -N1`, `-d -N10`, `-d -N1`}, 140 rows. A last column, **Δ vs planted**, compares the search with
  the planted partition of its network and objective. On a planted row it compares planted with
  one-level, since a planted partition worse than one-level is no reference.
- **30 rows are new:** 21 planted scores, 7 plain `-2d -N1` at the density the `-C -N1` table lacked,
  and om2 E100k's two regularized `-N1` rows (it had `-N10` only, F47).
  - `columnar_wip/bench-om-controls.py` measured them: 3 reps spread across the batch, load 7–12.
  - The seven plain planted rows the table already had were scored again and gave the same bits.
  - Every carried row is #1136's new arm standing for both arms
    (`columnar_wip/combine-om-controls.py`).
- **Labels:** `om5_N256_E100k`, not `om5`. The bare form meant E100000 for om3–om8 but E50000 for
  om2.

**What the pairing shows.**
- **One `-N10` search ends above its control:** om5_N256_E100k `--regularized`, +1.89% in bits
  (`-2d` 7.973195 bits in 4.81 s; planted 7.825626). Daniel's recollection was ~7.5 bits for that
  planted value. It is 7.826 in both engines, against one-level 7.989: planted beats one-level by
  2.05%, and the search by only 0.20%.
- **A better partition exists.** Seeded from the planted partition (`-C -2d --regularized -c planted`),
  the search reaches 7.770 bits at `-N1` and 7.770 at `-N10` (53–54 top modules), 0.71% below
  planted. This is #1042, closed as documented in F61.
- **`-N1` cells above planted** are #1121's lone hierarchical trial (F59): plain `-d -N1` on om2
  (both densities), om5, om6 and om7. The one new row among them is om2_N256_E100k
  `-d --regularized -N1`, at 7.489 bits in 0.468 s (3 levels, 320 top modules), +7.52% above planted.
  Its `-2d` partner reaches 6.951 bits, so it is the same mode under the regularized objective.
- **Nine regularized blocks have planted worse than one-level:** om3–om8 at E50k and om6–om8 at
  E100k. There the column strikes the search deltas.

**Found on the way.** wikispeedia sits above OO in bits at `-d` (+0.38%, −68% in seconds) and at
`-2` (+0.27%, −57% in seconds). Seeds 456, 7, 11 and 99 give +0.37% to +0.47% and +0.22% to +0.42%,
so it is systematic. No finding or issue had it. Filed as #1157.

### F67 — The objective-option warnings asked the object-oriented objective under `-C` (#1140) (2026-10-11)

#956 added two run-path warnings for options the objective does not act on:
`--entropy-corrected has no effect on this run` and the same for `--preferred-number-of-modules`. They
decide from `m_optimizer->implementsObjectiveParameters()`, which is true only for
`BiasedMapEquation`. `initOptimizer` still builds that object-oriented objective under `-C`, so on
state, multilayer and meta-data input the warnings fired although the columnar engine applies both
options: `addColumnarCorrections` attaches `BiasedEntropyCorrection` and `PreferredModulesCorrection`
whenever the options are set, on top of whatever meta-data, memory or lossy correction the input adds.

| input | flags | warned | bits (2.011405238 without the flag) |
|---|---|---|---|
| states.net, multilayer.net | `-C --entropy-corrected` | yes | 2.169200009 |
| states.net, multilayer.net | `-C --preferred-number-of-modules 3` | yes | 2.592666098 |
| states.net | `--non-redundant --entropy-corrected` (implies `-C`) | yes | 2.086651348 (1.928856578 without) |
| states.net | `-C --no-infomap -c states_states.clu --entropy-corrected` | yes | 2.169200009 |
| ninetriangles.net | `-C --meta-data <file> --entropy-corrected` | yes | 3.714052696 (3.371875026 without) |

**Fix.** The check asks `InfomapBase::appliesObjectiveParameters()`: true under `-C`, otherwise the
object-oriented objective's answer as before. It sits next to `addColumnarCorrections`, so the claim
about what the columnar engine attaches is next to the code that attaches it. The master-resident
warning function changes by the one call in its `if`. The meta-data warning in the same function
avoided a branch-only symbol by rewording, but no wording helps here: under `-C` "has no effect" is
false.

**Review addendum: one `-C` path does score through the object-oriented objective.** `--no-infomap`
without an input partition scores the tree `initNetwork` left, every leaf under the root. The
columnar stack cannot hold a tree with no modules, so `evaluateColumnarPartition` falls back to
`objectOrientedTreeCodelength`, and there the two options part ways:
- the entropy term comes from `m_optimizer` alone, so on state input it is missing: states.net
  `-C --no-infomap` reports 2.251629167 bits with and without `--entropy-corrected`;
- the module-count penalty is added by hand (the swap from the master sync that filed #1068), so
  `--preferred-number-of-modules 3` applies: 4.251629167 bits.

The first cut silenced the entropy warning on that path too. It now warns there on its own
(`warnOnColumnarObjectOrientedScoring`), for the entropy correction only. "No input partition" is the
exact condition, decidable before the trials: every partition source gives the tree modules. A
depth-1 `.tree` becomes singletons (initTree's two-level shortcut), a bare top-level leaf in a deeper
tree gets a synthetic module (the padding), and nodes a `.clu` or an initial partition leaves out get
modules of their own.

**Two reporting gaps, noted and not fixed.**
- **The one-level reference** is `calcCodelength(m_root) + calcTreeCodelengthCost(1)` through
  `m_optimizer`, so under `-C` on state, multilayer and meta-data input it has neither term. states.net
  `-C --entropy-corrected` prints `One-level codelength 2.251629167`, and its relative savings
  (3.66087%) compare a corrected codelength with an uncorrected reference. The search's one-level
  guard uses the columnar `oneLevelCodelength()`, so no returned partition depends on it.
- **The module-less fallback** above still lacks the entropy term. It is warned about now, not
  repaired; repairing it would move a reported codelength and is a separate change.

**The module-less `--preferred-number-of-modules` count differs between engines.** On ninetriangles
`--no-infomap --preferred-number-of-modules 3`, OO reports 28.74554553 bits and `-C` 6.745545529, on
a one-level codelength of 4.745545529. OO charges |27 − 3| (`calcTreeCodelengthCost(root.childDegree())`
counts the 27 leaves under the root as top modules) and `-C` charges |1 − 3| (the root as the one leaf
module). This is #1068's question, which level owns K, in its degenerate form; nothing here changes it.

**Verified on the benchmark networks (2026-10-13).** The toy inputs above are where the bug was
found; this is the same check on 15 inputs of the benchmark set. Each runs without and with each
option, `-N1 --seed 123` (air30k (meta): seed 456, since OO does not finish seed 123, #1134), on OO
and on `-C` with this PR, and `-C` again on the old binary for the warnings. Cells are the change in
bits against the same engine without the option; "warns" means the run printed the option's "has
no effect" warning. Driver `verify-1140-warnings.py`, rows `1140-warnings.tsv`. These and the
snapshot drivers and rows below are not kept on the branch, only at #1140's head `f4f75f81`.

| network | input | OO `--entropy-corrected` | OO `--preferred-number-of-modules 5` | `-C` `--entropy-corrected` | `-C` `--preferred-number-of-modules 5` | `-C` before this PR |
| --- | --- | --: | --: | --: | --: | --- |
| jazz | ordinary | +0.39% | +0.12% | +0.39% | -0.26% | silent |
| netscience | ordinary | +11.83% | +8.03% | +7.12% | +8101.20% | silent |
| powergrid | ordinary | +59.96% | +6.94% | +6.95% | +2777.66% | silent |
| polblogs | ordinary | +0.23% | +0.45% | +0.33% | +2.02% | silent |
| word_assoc | ordinary | +0.08% | +4.90% | +0.15% | +4.68% | silent |
| web-NotreDame | ordinary | +24.45% | +7.19% | +1.43% | +50562.36% | silent |
| lazega | ordinary + meta-data | =, warns | =, warns | +0.55% | +2.80% | warned on both |
| malaria | multilayer | =, warns | +0.0040%, **warns** | +0.02% | +180.57% | warned on both |
| air30k | state | =, warns | +0.0030%, **warns** | +0.0037% | +50.52% | warned on both |
| air30k (reg.) | state | =, warns | =, warns | +0.0036% | +46.94% | warned on both |
| air30k (meta) | state + meta-data | =, warns | did not finish | +0.0033% | +72.84% | warned on both |
| wikispeedia | state | =, warns | =, warns | +0.68% | +471.84% | warned on both |
| om4 E100000 | state | =, warns | +6.50%, **warns** | +2.40% | +133.04% | warned on both |
| om4 E100000 planted, --no-infomap -c | state | =, warns | =, warns | +2.38% | +160.03% | warned on both |
| air30k, --no-infomap (no partition) | state | =, warns | =, warns | =, warns | +64.36% | warned on both |

- **`-C` with this PR warns exactly where the option leaves the bits unchanged**, on all 15 inputs.
  The one warning left is the entropy term on air30k `--no-infomap` without a partition, the
  object-oriented fallback described above. The old binary warned on 17 cells whose bits the option
  moved: both options on every non-ordinary input, and the module preference on that fallback.
- **The OO entropy warning is right everywhere**: on every non-ordinary input the bits stay put.
- **The OO module-preference warning is not.** It fires on every non-ordinary input, and on three of
  them the option moves the result anyway: malaria (+0.0040% in bits, 142 → 140 top modules), air30k
  (+0.0030%, 250 → 19) and om4 E100000 `-2d` (+6.50%, 1 → 2 337). The objective never charges the
  cost there, but three object-oriented control-flow gates read `preferredNumberOfModules` whatever
  the objective: the one-level fallback (`preferredNumberOfModules == 0` in its guard, which is what
  turns om4's collapse into 2 337 modules at 8.503 bits), the super-module search (only when
  `numTopModules() > preferredNumberOfModules`) and `dissolveUnprofitableModules` (skipped when it is
  set). All three are on master, so the half-true warning is #956's, not this branch's; it is not
  changed here.
- **OO air30k (meta) `--preferred-number-of-modules 5` did not finish in 15 minutes** on seed 456,
  where the run without the option takes 9 s. Same run shape as #1134 (OO super-module search
  with `MetaMapEquation`), not followed up here.
- **The `-C` module-preference penalties are large** (+2 778% on powergrid, +50 562% on web-NotreDame):
  the columnar engine charges |K − 5| on the leaf-module count, which no search can bring to 5 on
  those networks. That is #1068's question, unchanged here.

**Snapshot session (2026-10-11).** Old = `501f523a` (md5 `eddfdee9…`), new = `78d58569` (md5
`acb26dc5…`), both fresh `MODE=release OPENMP=0` builds, on the fetched inputs. Every configuration
of the #1136 snapshot, both arms, 1 033 runs. Driver: `bench-1140.py`; rows: `1140-ab-results.tsv`.
- **Nothing moves.** All 177 paired configurations are bit-identical in bits, top modules and levels
  on every run. Instructions: −2.53% to +0.60% (median −0.03%), and every cell beyond ±0.3% is a row
  under 0.07 s.
- **It was a different machine from every earlier snapshot**, and it ran the same source as fast. The
  old column reproduces #1136's new column in bits on all 177 configurations, at 0.991× its seconds
  (median over 341 cells of at least 0.05 s, quartiles 0.96–1.02). So the carried OO cells still
  compare in seconds as well as in bits.
- **Load from other work on the machine reached 165** (1-minute average; median 7.8), and it inflated
  single runs by up to 7.9× in seconds at unchanged instructions: F10 word_assoc (pref.) took 34.2 s,
  against 4.35 s in #1136 and 3.52 s re-measured. Two more rounds re-measured both arms of every
  distorted cell. After them, 41 cells read more than 1% slower in seconds and 57 more than 1% faster.
  The largest slow one, om3 E50000 `-d -N10` at +6.0%, is one lucky old rep: the medians are 4.50 s
  (old) and 4.49 s (new).

**Second session, after #1158 merged (2026-10-13).** #1158 (F66) turned the family table into a grid
with a planted control per block and renamed the om labels, and changed nothing under `src/`: a clean
build of the new tip `d5e32d85` gives the old binary's md5. So the first session stands, relabelled
(`combine-1140-snapshot.py`), and a second session measured the 37 family configurations
#1158 added or re-scored, old against new (`bench-1140-controls.py`, 222 runs at load
4.6–6.0). All 37 are bit-identical between the arms and equal #1158's values, at 0.864× its seconds.
- **A table the assembler skipped.** `assemble-hier-gaps.py` treats every line that starts with `#` as a
  heading. In #1158's OO section a prose line wrapped to begin with `#1136`, which ended the section
  before its table, so that table kept its cells instead of being rebuilt. It did not matter in #1158,
  where every cell was carried; here it left #1136's columnar seconds in the OO table until the line
  was rewrapped. Keep `#` off the start of prose lines in the snapshot.

**Lesson.** Check each cell against the previous snapshot's time for the same source, not only old
against new. Under load, both arms of a row can inflate together, and old-vs-new sees nothing wrong.
web-NotreDame `-C` read 49.6 s (old) and 39.5 s (new) in the first pass, against 20.6 s in #1136 and
18.1 s / 18.0 s re-measured.

### F68 — #1042's root cause: the columnar search counted recorded teleportation twice (2026-10-13)

Base of the investigation: tip `d5e32d85` (#1158 merged; binary md5 `54c8b6b2…`, #1136's file). The
snapshot session at the end is on the tip after #1140 / #1161, `4c3e5c7b`.

**How it was found.** Revisiting #1042 against its planted control (F66), a trace of the regroup
ladder on om5_N256_E100k `-2d --regularized -N1` showed the move loop scoring partitions on a
different scale from the stack scorer. For the trial's own 93-module partition the move loop read
8.617 bits where `hierarchicalCodelengthFromStack` read 7.975, and the offset was not constant: 1.03
bits on a 201-module ladder candidate, 0.65 on the collapse. So the ladder kept the collapse (8.627
against 8.990 in move-loop units) although the candidate was better (7.961 against 7.975 in true
units). Plain om5 had no offset (6.963281 both); first-order jazz `-2 --regularized` had 0.51 bits
(move loop 7.980, scorer 7.469, same 2-module partition), netscience 4.97.

**The bug.** `ColumnarLevel::linkEnter / linkExit` must carry link crossings only; the core adds the
teleport half per module (`moduleTeleEnter/Exit`, from the aggregated `t` and `w`), because that half
is a product of two aggregates and does not sum (F49). FlowCalculator stores a node's enter/exit as its
total boundary rates whenever teleportation is recorded (`--regularized`, `--recorded-teleportation`),
the object-oriented convention — OO's `getDeltaCodelengthOnMovingNode` treats them as totals and adds
the node↔module teleport flow as an extra delta, which is consistent. The columnar leaf builders
(`InfomapBase::buildColumnarLeafInput`, `ColumnarTwoLevel::buildFromLeaves`) copied the totals into
the link-only fields. Every module rate in the move loop and in every aggregated level (which
inherits `m_mExit`) then held `Σ members' t(1 − w)` on top of the module's own `t(1 − w)`, and
likewise for enter. The stack scorer rebuilds module boundaries from the link CSR (`aggregateLevel`),
so every reported codelength was right; only the search steered by the biased value. Fix: strip each
leaf's own teleport rates once, when the leaf level is built (`columnar::stripLeafTeleportRates`). With
it the move loop and the scorer agree exactly (jazz 7.251756 = 7.251756; om5's 70-module candidate
7.841608 = 7.841608). Runs without recorded teleportation never reach the strip and are bit-identical.

**What the bias did — a brake on the collapse.** The double count charged every module an extra exit
of about its own teleport flow, which does not shrink when modules merge. That cancels much of the
regularized objective's reward for growing a module (`t_A·w_B + t_B·w_A` per merge, superadditive in
size), the reward that drives greedy search into one module. So the biased objective was a better
guide on weakly modular networks, and the true objective is the one OO fails on: OO `-2d --regularized
-N1 --seed 123` returns one-level on om4–om8 E100k (7.984230648 … 7.99515376), against the tip
columnar's 7.535 / 7.974 / 7.980 / 7.951 / 7.985. With the fix alone, the columnar trials collapse too:
om5/om7/om8 E100k trials return exactly one-level, and the deep repair's one-module rescue pulls the
run back below it (0.35–0.6 s per run); om2_N256_E50k collapses on all ten `-N10` trials (+5.17% in
bits, where tip trials 2–10 reach ~7.54).

**Why #1042 fails against its planted control.** om5 is the last network of the om ladder whose
planted partition beats one-level under the prior (om2 −12.5%, om3 −8.7%, om4 −5.3%, om5 −2.05%, om6
+0.34%, om7 +1.76%, om8 +3.59%): it sits at the detectability edge. With the true objective the regroup
ladder does propose the structure (rung 1: 70 modules, top module 9.6% of the flow), but it judges
rungs at pass-1-block granularity, and under recorded teleportation the pass-1 blocks are impure: the
teleport term pays for merging states across communities from the first sweep. A structured candidate
pays for every impure block until its leaves are re-sorted; the collapse, holding them all, pays
nothing. om5: 8.113 against the collapse's 7.993 at block granularity, 7.842 against 7.993 once
leaf-tuned.

**The collapsed-winner comparison.** After the fine-tune, if the winner's largest module holds ≥ 90%
of the flow (`kCollapsedModuleFlowShare`, F61's free gate), leaf-tune the ladder's best non-collapsed
rung too and keep the better. Three details, each measured:
- **Flow share, not leaf share.** A first version reused `kWholeNetworkModuleShare` (0.95 of the
  leaves) and never fired on om2_N256_E50k: the collapse holds 99.9% of the flow there but its crumbs
  keep many low-flow states.
- **Detector rungs compete.** The escalated ladder's structured rungs on om2_N256_E50k are poor (500
  modules); the detector's rung 0 (63 modules, top 13%) is the one that tunes to the planted scale.
  Including it: `-N1` 7.924 → 7.589, `-N10` 7.924 → 7.567 (tip 7.535).
- **A 5% gap bound** (`kRunnerUpTuneGap`). Over the 98 comparisons of the om family at `-2d
  --regularized -N10`, every candidate that won started 0.34–4.57% behind the tuned winner, every one
  that lost 6.19–12.99% (om7 / om8 E100k and om3–om6 E50k lose all ten). The bound skips exactly the
  tunes that cannot win.

**Where the time goes** (om6_N256_E100k `-2d --regularized -N10`, phase timers, s over 10 trials,
biased → fixed): aggregation 1.20 → 2.22, trajectory repair 0.08 → 1.07, detector ladder 0.005 → 0.35,
winner fine-tune 0.34 → 0.10. The aggregation now stalls fragmented (≈2,700 modules over 4–7 passes)
instead of collapsing in two, which is the plain objective's cost profile (plain om5 `-2d -N1` 1.62 s;
fixed regularized 1.6 s). Those costs are what the cuts below went after.

**Two time cuts, first gated, then measured everywhere.** Daniel picked two cuts after the measurement
above: (a) skip the trajectory repair when the regroup ladder runs next, since its 0.1–0.3% at the
fragmented level is replaced by the ladder's rungs; (b) make an aggregation pass that improves the
codelength by less than 1e-4 of it the last one (`kAggregationStallGain`). Both, and the collapsed-winner
comparison, were first gated on recorded teleportation so that every other row stayed bit-identical.
Daniel rejected that: core search changes are not limited to the flag that motivated them, at least not
without measuring them more generally, and bit-identity has no value in itself. Ungated and screened on
the 148 searches without recorded teleportation (1 rep): the comparison never fires there (0 codelengths
change); the stop changes one (−0.003%) for −2.0% in seconds; the skip changes 35, mostly +0.01…+0.09%,
air30k (meta) L* −0.52%, but om2_N256_E100k `-d -N1` +2.97%, for −4.3% in seconds. The skip's premise —
the ladder replaces the repaired partition — holds only under recorded teleportation; on plain memory and
metadata input the repair still pays. So the skip is dropped, and the comparison and the stop apply to
every run. The rescue's yield bar (`kFreshYieldOneModule` 5e-4 → 1e-4) was tried for om7 and dropped:
+3% / +12% in seconds, om7 unchanged.

**Beyond the om family — the cost Daniel ruled on.** Every non-family benchmark network was run under
`--regularized` (and `--recorded-teleportation` where directed), tip against this PR, 3 interleaved reps
(the snapshot's REG table holds the final session). Gains: web-NotreDame −17.0% in bits
(`--recorded-teleportation`) and −2.9% (`--regularized`), netscience `-2` −3.1%, word_assoc
`--recorded-teleportation` −0.96%, jazz up to −2.4%. But networks whose regularized answer is one module both
before and after pay for nothing: word_assoc +116…+213% in seconds, powergrid +56…+77%, polblogs +41…+78%.
The bias had made the first pass collapse into one module almost at once (word_assoc: 22 pass-1 modules, the
largest 93.5% of the flow, against 2,023 with the fix), so every later stage was trivial; the corrected search
does the normal work at every stage, about what OO spends (word_assoc 2.47 s against OO 2.54 s, powergrid 0.13
against 0.22 s). Two shortcuts were tried and failed: stopping the move loop's sweeps once one buys < 1e-4
of the codelength (0–9% in seconds on these rows; at 1e-3 web-NotreDame and om2_N256_E50k lose bits), and
skipping the second up-build setting when the first build is already worse than one-level (0–10%). The old
biased search is no one-module oracle either: on jazz `-N1` it returns one-level where the corrected search
finds 7.252 (−2.4%). Daniel's call: ship, document the cost, file the shortcut as a follow-up. wikispeedia
`--regularized` ends +0.10–0.21% in bits, but both columnar arms were already above OO (OO 4.2865, tip
4.3075, this PR 4.3164), the gap #1157 has for the plain objective.

**Still open** (#1164 one-module shortcut, #1165 wikispeedia, #1166 om7 / om2). om7_N256_E100k +0.34–0.36% in bits: both partitions are one giant
module plus crumbs (tip 96.7% of the flow + 167 crumbs at 7.9488; now 98.0% + 47 at 7.9777); every corrected
trial collapses (OO: one-level) and the one-module rescue extracts fewer crumbs. om2_N256_E50k `-N10`
+0.43% / +0.71% (the same rows are −4.31% at `-N1`). A one-module shortcut for recorded teleportation.

**Per feature, in the snapshot session** (2026-10-14, one session; old = fresh build of the tip
`4c3e5c7b`, md5 `1a1fb5a5…`; new md5 `ccc09e19…`; arms fixonly on the recorded-teleportation searches and
cmp everywhere; another benchmark shared the machine at load 6–13, so instructions retired are the
steady axis). Earlier sessions measured the gated versions, on the previous tip `d5e32d85` and on
`4c3e5c7b`; all of their runs agreed in codelength across the tip change (#1140 is diagnostics only).
- Family (56 recorded-teleportation searches): old 1107G, leaf fix 1483G (+34.0%), + comparison 1561G
  (+41.0%), + stop 1452G (+31.2%).
- The 49 other recorded-teleportation searches: 815G → 1008G → 1008G → 1005G (+23.3%).
- The 225 configurations without recorded teleportation: comparison +0.0%, comparison + stop −3.19% in
  instructions (−1.7% in seconds), and one configuration moves, by −0.0026% in bits.
- Every family search under `--regularized` ends at or below its planted control except om2_N256_E50k
  (+0.25%; it was +4.77% at `-N1`), and om5 sits at −0.52% / −0.00% (was +1.89%). air30k (reg.) drops
  0.13% in bits, which takes #1135's gap to OO from +0.14% to +0.02%.

**Found on the way.** `assemble-hier-gaps.py` read any line starting with `#` as a heading, so the prose
line "#1136 measured on the fetched inputs" reset the OO section and its table was never regenerated —
harmless while that table was carried, wrong as soon as a columnar cell moved. It now matches `# ` only.

### F69 — Master sync through #1162: the columnar search is untouched, #1142 moves OO, and the input fingerprint is the one cost (2026-10-14)

Merges 54 master commits since #1077 (#1082 through #1162) into the branch as `b4524f2f`.
Conflicts: `InfomapBase.cpp` (keep the branch's `maybeDeepRepairBest`, take #1148's measured
`threadsUsed`; no columnar code opens a parallel region, and the parallel-trial loop records its
team) and the two `twotriangles_top_level_leaf*` fixtures, which both sides had added with the same
rows. The one follow-up the merge itself needs is #1082's: a bare top-level row now reads as `k:1`,
so `-C` prices `twotriangles_top_level_leaf.tree` like the explicit module, 3.014170945 bits instead
of 2.714170945 (checked on both binaries before moving the pin).

**The session reproduces the last one.** The old arm, a fresh build of the tip `aa4f8689`, is
byte-identical to #1163's new arm (md5 `ccc09e19`). All 332 columnar codelengths match that session
and instructions agree to a median +0.02%, every configuration above 0.3G within ±1%. Below 0.3G they
do not: ninetriangles, lazega and jazz scatter up to ±7% (±5M instructions) between sessions on one
binary, which is process startup. Instructions retired are a reliable code-speed measure only above
that floor.

**Columnar: bit-identical on all 332 configurations, and the input fingerprint is the whole cost.**
#1096 made every run hash each input file byte by byte (FNV-1a), and that costs a constant ~7.7
instructions per byte on every input from malaria (0.8 MB, +6M) to web-NotreDame (21.5 MB, +177M).
Subtracting 7.7 per byte of network, `.clu` and `.meta` leaves a median of −0.000% over the 296
configurations above 0.3G (5th–95th percentile ±0.11%). A throwaway build with the hash returning
early is back at the old count (om5_N256_E100k planted: new +1.98%, gated −0.24%; web-NotreDame `-C
-N1`: new +0.68%, gated −0.00%). It matters on runs that do little else: the planted `--no-infomap -c`
rows pay +1.3% to +2.3% in instructions. Filed on master as #1167 (shared code).

**OO: 14 of 28 configurations move, −0.008% to +0.046% in bits, all from #1142.** Master builds just
before #1142 (`c6aec7ad`), at it (`d01700a3`) and at #1159 (`b6f0dacc`) put every one of the 14 changes
on #1142, which drops the aggregation pass that merges nothing and so shifts the seeded search path.
#1159, #1160 and #1162 change none of them. Those chain runs went seven at a time, and their
instruction counts did not mix cleanly with the sequential sweep's: powergrid reads −2.2% and then
+2.1% across two steps where its codelength does not change. Compare instruction counts within one
batch only; across batches only the large moves survive (air30k −7%/−8%, malaria −6%/−9% at #1142).

**OO air30k (meta) finishes now** (8.243378829 bits `-N10` in 24.9 s; 9.225476493 `-2 -N10`), and is
no comparison for the columnar row: see the F39 addendum.

### F70 — The columnar trial printed the object-oriented rescore as its "Initial" partition (2026-10-19)

At default verbosity, a `-C` trial printed one line: `Initial  codelength …, N top modules`. That line
comes from `initTree`, which the trial calls *after* the search to turn the result into the output tree.
So it showed the search result, scored by the object-oriented objective, under the label for an input
partition. At `-v` the closing `columnar: codelength X, materialized Y, N levels` was printed after the
one-level fallback. It paired the fallback's codelength with the rescore of the tree the fallback had
just replaced. The run-level passes (flat rescue, deep repair, dissolve) printed under the last trial's
`Output` lines. The columnar trial now prints a `Columnar` status line with the engine's own value and a
`Fallback` line. The passes have a `Post-processing` section of their own. The rescore is a `-v` line,
shown only where it differs at printed precision.

How far apart the two scores get: on an N512 om7 E300000 network outside the set, the
connected-component partition scores 9.072942334 under `-C` and 9.072942349 under OO, but only with
`--regularized`; with `--recorded-teleportation` alone the two agree to every printed digit. On om3 E50k,
om8 E100k and the N512 network the package generates from the same parameters, they agree to every
printed digit; on om7 E100k they differ by 1e-9. At 1.6e-9 of the codelength, rounding cannot be told
apart from a formula difference. On that network the trial ends *exactly* on the component partition, as
it does on 8 of the 14 om rows under `-2d --regularized -C -N1`. That is #1348.

**Measurement.** The snapshot carries OO with `bench-sync.py --carry-oo`, the rule for a change the OO
engine cannot feel. Under a 1-minute load of 8–29 from interactive applications, single `-N10` runs spread
from −12.6% to +19.1% in seconds (5th–95th percentile) on two arms whose instructions agree to a median of
−0.009%. The eight slowest, re-run interleaved as the minimum of 5 per arm, land between −4.8% and +2.1%.
The whole set's summed seconds go from +1.36% to −1.62% once those eight take their interleaved values.
Under that kind of load, a single run's seconds are not evidence. Quote instructions, and re-time the
outliers interleaved before reading anything into them.

### F71 — The module merge priced recorded teleportation as zero, and OO's extra candidates do not stop the collapse (#1357, #1348) (2026-10-20)

**What the deep repair finds on the #1348 row.** On om3_N256_E50k, `-2d --regularized -C -N1 --seed 123`,
the run-level deep repair ends at 97 modules and 7.919347810 bits. One of them is a core module holding
93.4% of the giant component's flow and all 335 small components. The other 96 are satellites cut out of
the giant component, each with at most 0.2% of its flow. So the result is coarser than the component
partition the trial ends on (the small components are folded in) and finer on the giant component. It is
not a rung between the trial's 2883 fragments and the 336 components.
- **The fragments nest in it.** 2790 of the 2883 lie wholly inside one deep-repair module, a flow-weighted
  purity of 0.98.
- **Moving each fragment whole to its majority module** scores 7.958357259 bits, below one-level
  (7.969664223), before any fine-tune.
- **The same satellites with the small components left as their own modules** (432 modules) score
  7.976147344, above one-level. So the small components have to join the core.

**Why the trial cannot get there.** Every state of the 335 small components shares its physical node with
a state of the giant component. Merging any one of them into the giant's module is downhill on its own
(four random ones: −0.00016 to −0.00035 bits each), so this is not F42's superadditivity. The merge pass
behind module coarsening, `mergeLeafModulesWithinParents`, never made such a merge, for two reasons.
- **It proposed only link-connected pairs.** Co-physical partners come only with `COL_COMERGE`, off by
  default.
- **It priced every merge from link flow only.** Under recorded teleportation a module's enter and exit
  also carry (T − t)·w and t·(1 − w), which the move loop and the exact score include. For a component
  with no links, every merge looked like pure cost.

With both fixed in a throwaway build, the trial coarsens 336 → 1 by itself, 8.028046874 → 7.969664223
bits, at no measurable time cost. The run's final result does not move (7.919347810 bits): the
satellites still come only from the deep repair's top-down split.

**Neither half generalizes the same way, and OO's mechanisms do not help.** I swept one throwaway binary
over the 158 memory and metadata configurations of the set: 73 at `-N1` (fastest of 2) and 85 at `-N10`
(1 run). Variants were selected by environment variable, interleaved. Two variants answer the question
whether OO's search mechanisms would help: OO's random moves (5 random target modules for each unit with at
most 2 links, as in `InfomapOptimizer.h`), and co-physical move candidates. The latter is what OO's
`MemMapEquation::addMemoryContributions` adds: every module holding a co-physical state becomes a
candidate. Columnar has done that only under `COL_COMERGE=all`.

| variant | `-N1` better / worse / same | `-N1` s | `-N10` better / worse / same | `-N10` s | worst loss |
|---|--:|--:|--:|--:|--:|
| teleport pricing in the merge pass | 15 / 1 / 57 | +1.0% | 11 / 8 / 66 | −1.7% | +0.018% bits |
| + co-physical merge partners (`COL_COMERGE=merge`) | 42 / 16 / 15 | +71% | 54 / 11 / 20 | +85% | +0.53% bits |
| + co-physical move candidates (`COL_COMERGE=all`) | 39 / 33 / 1 | +830% | — | — | +0.58% bits |
| the same, heaviest co-physical module only | 31 / 41 / 1 | +182% | 48 / 32 / 5 | +259% | +4.7% bits |
| OO random moves | 37 / 36 / 0 | +9% | 57 / 22 / 6 | +19% | +4.9% bits |

The seconds are summed over the rows.

- **The pricing is a defect fix and ships on its own** (this PR).
- **Co-physical merge partners snowball** through community boundaries, the community-blind pull of F42:
  om6_N256_E50k `--regularized` collapses to 2 modules (+0.53% bits), om8_N256_E50k to 3 (+0.22%).
- **Co-physical move candidates find real structure on a few rows,** air30k with metadata −2.9% in bits
  (0.80 → 1.15 s) and wikispeedia `--regularized` about −0.5%. But they lose as often as they gain on the
  om rows, at 2–12× the seconds there, and capping them at the heaviest module does not fix that. They
  stay a knob. The air30k gain is a lead for its own investigation.
- **Random moves are a coin flip**, with collapses to one module on `--regularized` om rows (om2_N256_E50k
  +4.9% bits, om4/om6 about +0.7%).
- **OO has both mechanisms all the time and still collapses on the #1348 row**: one module, 7.969664223
  bits, in 3.8 s.

So #1348 stays open. The trial's collapse needs a group-level operator: the probe that groups fragments
is blind to the physical codebook, and the pairwise co-physical merge that sees it snowballs. A pairwise
candidate is not the operator that fixes it.

**A side note on the regression test.** On the clique-ring fixture with *undirected*
`--recorded-teleportation`, OO and columnar score the same partition about 0.38 bits apart. That is the
undirected restore case #1194 fixed on master: undirected flow does not teleport, so the option becomes a
no-op there. It reaches this branch with the next sync, so the test for this PR uses directed flow:
ninetriangles with `ninetriangles_crossing.meta`, `--directed --recorded-teleportation --seed 1`, where
columnar ended at 5.317367595 bits against OO's 5.265907296 and now reaches OO's partition.

**This PR's snapshot.** The fix as committed differs from the throwaway in two ways. It sums each module's
teleport flow from the leaves, as the exact score does. It also adds the parent's own teleport exit to the
parent's total use when there is a grandparent level. On the whole set, old (`e0caf82a`) against new
(`03643cd0`), 36 of the 332 columnar configurations change, all under recorded teleportation; the other
296 are bit-identical.
- **27 get shorter in bits**, up to −1.22% (wikispeedia `-d --recorded-teleportation -N1`).
- **9 get longer, each by less than 0.02%.** Other seeds give both signs, except a +0.013% to +0.018%
  tilt on om4_N256_E100k `-N10`.
- **The one real cost in seconds** is om2_N256_E50k `--regularized`: +50% to +61% at `-N1` and +12% at
  `-N10`, in step with instructions, for −0.33% in bits. All of it is the deep repair accepting more
  merges.
- **Every other outlier re-timed interleaved** lands within −7.2% to +7.3%, this session's resolution in
  seconds.

### F72 — Master sync through #1365: master fixed the flow in code this branch retired (2026-10-21)

Master's flow fixes since #1162 landed in three places this branch had replaced:
`InfomapBase::initEnterExitFlow()`, the `m_calculateEnterExitFlow` switch and the InfomapBase
variable-Markov-time block. The branch computes all of that in `FlowCalculator`, so the conflict
hunks there resolve to the branch, and each master fix had to be checked against what the branch
computes instead. Twelve of master's fifteen `FlowCalculator` commits change the flow itself and need
nothing. The rest needed the branch's own form of the fix. Each was measured with a throwaway probe in
`buildColumnarLeafInput` that compares the columnar leaf's link-only enter/exit (after the teleport
strip) with each node's actual link-flow sums.

- **Recorded teleportation needs one predicate on both sides.** #1194 made `FlowCalculator` store
  teleportation in enter/exit only when the walk teleports (`recordsTeleportation()`). The columnar
  strip and module pricing still read the raw `--recorded-teleportation` flag, so under undirected,
  undirdir, outdirdir and rawdir flow the strip removed teleportation that was never added: leaf exit
  1.3e-2 too low on `modular_wd`. Even before the merge, columnar priced teleport steps those walks do
  not take, from the teleport flow `FlowCalculator` gives every node (α × node flow) whatever the model:
  `modular_w --recorded-teleportation` 3.932892780 bits against 3.048111860 plain; rawdir, outdirdir
  and undirdir 3.745619393 against 2.846605320. With the four columnar checks on
  `recordsTeleportation()`, each equals its plain run, and `--regularized` under a model that does not
  teleport is ignored as on master (#1196). This also closes the undirected case F71 left for the sync.
- **Regularized enter/exit from the links, not from node flow.** The tip stored node flow minus
  self-teleportation minus self-link flow, which equals links plus teleportation only while node flow
  balances the link flow. Markov time scales the link flow and not the node flow, so the columnar leaf's
  link crossings were off by 1.6e-2 to 3.6e-2 per node (`-d --regularized` at `--markov-time` 2 and 0.5,
  `--variable-markov-time`; undirected `--markov-time 2`). Master's branch (#1189), the links plus
  teleportation to and from other nodes, makes them exact.
- **Regularized multilayer: two ways the links reached enter/exit wrongly.** #1317 moved master's leaf
  enter/exit to `initEnterExitFlow()`, from the leaf edges. Here the multilayer flow function wrote them,
  (a) before global Markov time scaled the links in `finalize()`, so #1287's `--markov-time 2` case got
  module enter flow −0.663, and (b) with self-links, which it classifies as inter-layer links because
  both ends share a physical node: on `multilayer_intra_inter.net` with three intra-layer self-links,
  each such node's enter/exit was master's plus its own self-link flow (0.153312 + 0.009055 = 0.162367).
  The branch's OO then priced 2.114266699 bits against master's 1.934272461. The function now writes
  only the teleportation part, and `finalize()` adds the stored link flow without self-links. Leaf
  enter/exit equal master's on 21 configurations (with and without self-links, `-d`, Markov time 2 and
  0.5, variable Markov time, `--no-self-links`, two-level), and OO matches master's codelength on all.
- **Variable Markov time** in `FlowCalculator::applyVariableMarkovTime` still had the three bugs master
  fixed in the retired block: a running maximum of the undirected opposite scale in link order (#1264),
  no floor on the largest scale (#1191, #1334), and a pair listed both ways counted twice (#1203). Both
  engines read that flow: ninetriangles gave 3.389744693 bits against master's 3.402075986, and two
  disjoint links failed as degenerate flow (0 bits of scale) where master gives 1 bit. Fixed in place;
  OO matches master on every probe, and columnar too except where its search finds a shorter partition
  (`modular_wd -d`: 3.197 against 3.267).
- **The entropy correction's divisor** is static here so both engines share it, and master's #1203 count
  is a member, so it would not compile. One rule now feeds both: `1 2 0.5` plus `2 1 0.5` scored 2.18735
  bits against 2.24146 for the summed `1 2 1` on the tip, in both engines, and 2.24146 for both inputs now.
  Summing the pair on input instead of counting it once at each consumer is #1366 (master).

Left as it was: columnar's regularized multilayer objective has no per-layer teleport prior (#828), so
on `multilayer_intra.net` it reports 1.70 bits against OO's 2.30 (the tip: 1.73 against 2.28). Not
introduced here.

**This sync's snapshot** (old `13c27f95`, new `04bae660`, both engines measured). Columnar: 310 of 332
configurations bit-identical; the 22 that change are all `--regularized`. Cross-scoring the old binary's
partition with both binaries splits them: on 15 master changed the objective (lazega, every pair listed
both ways, is #1214's count: +2.6% to +2.8% in bits in both engines), and on 7 (wikispeedia and air30k
`-d`/`-2d --regularized`) the objective is the same and the columnar leaf input became exact. The tip's
node-flow shortcut was off by 1.4e-4 on wikispeedia and 7e-8 on air30k at Markov time 1, which is enough
to change a trajectory: −0.19% to +0.17% in bits at seed 123, and 9 of 10 other `-N10` seeds shorter.
OO: 10 of 28 change, all longer and faster, from #1282 (memory networks) and #1292 (preferred number of
modules); master builds on both sides of each commit reproduce the old and new values exactly. The OO
instruction rise on unchanged results (+2.3% median) is master's too; its base and tip builds reproduce it.
One cost on unchanged results survives re-timing: on om5–om8 E50k `-d` the output is bit-identical, but
instructions are +1.3% to +2.4%. A `sample` profile puts it in `MemMapEquation::initPhysicalNodes`, which
master's #1241 (#1209) now runs over every module of the tree, and which the columnar engine reaches through
`initTree` on every trial's materialization (0.68% → 2.05% of samples on om8 `-d -N10`). Tracked as #1368.

**F72 addendum (2026-10-22): the sync's CI found the Markov-scaled link flow, and #1368 is fixed in it.**

- **The branch reported Markov-scaled link flow.** It made `FlowCalculator` the one owner of Markov time
  by scaling the link flow it stores in the network, which is also the flow the output reports. Master's
  new oracles (#1177, #1225) pin the other contract: node and link flow are those of Markov time 1, and
  Markov time scales only the link flow the map equation codes (`test/python/reference_flow.py`). On the
  sync PR's CI every Markov-time case failed: the reported link flow was `t` times the oracle's, the
  codelength oracles applied `t` to it again, and `--markov-time 0` (a valid boundary) left no link flow
  and stopped as degenerate. The codelengths themselves were right: OO matched master's at `t` = 0.5, 2
  and 3 on ninetriangles and modular_wd `-d`.
- **Fix:** the network keeps the flow of Markov time 1, and `FlowCalculator` writes the coded flow, scaled
  by the global and variable Markov time, into a second array that exists only when either is set. The
  enter/exit it derives, the OO leaf edges and the columnar leaf CSR read the coded flow. 270 Markov-time
  configurations are bit-identical on both engines, and `--markov-time 0` gives master's result.
- **Why the sync's own checks missed it:** they were the three native test configurations, and master's
  oracles are Python only. A sync has to run the Python suite too, slow tests included.
- **#1368, fixed here.** The columnar engine never runs the OO hierarchical search, the only reader of
  module-of-module physical nodes (`removeSubModules`), so under `--columnar` the memory objective
  aggregates the leaf modules only, as before #1241. On om5–om8 E50k `-C -d -N1` the instructions return
  to the tip's: −0.22% to +0.16%, from +1.3% to +2.4% with the merge alone, output
  bit-identical. Over the 277 unchanged configurations above 0.3G instructions the median moves from
  +0.074% to −0.002%, and the 95th percentile from +1.18% to +0.47%.
- **The reference-edit gate fails on every sync.** `scripts/check_reference_edits.py` refuses a PR that
  changes both `test/python/reference_*.py` and `src/`, and a sync that brings master's oracle edits does
  both. The two modules were byte-identical to master's. #1370 (master) leaves out every file HEAD has as
  `origin/master` has it, so a sync passes and an oracle edited on a branch together with `src/` does not.
- **Columnar is now slower than OO on air30k `-2`.** At `-C -2 -N10` it takes 4.51 s against OO's 3.46 s
  (interleaved, minimum of 5), +42% in instructions, for −0.31% in bits. Columnar's cost did not move in
  this sync; OO's fell 53% in seconds with #1282 (memory-network sub-searches code the module exit), which
  made its result 0.27% longer. The `-2` snapshot prose had kept the pre-sync comparison and is corrected.

**Second session** (columnar arms only, old `13c27f95` against `f8536bd9`, md5 `7b8bdfad`; OO carried from the
first). All 332 columnar results equal the first session's on both arms. Seconds: −0.92% in the sweep and
−1.64% with 42 outliers re-timed; the changed wikispeedia `--regularized` rows still cost +1.1% to +5.3% on
their new trajectories, as F72 explains.

### F73 — Boundary flow gets its own class; levels store total rates; sub-searches priced the parent exit without teleportation (#828 PR 1) (2026-10-22)

#828 needs the regularized-multilayer prior, recorded teleportation within each layer, in the columnar
core. It does not fit a `ColumnarCorrection`: corrections add a term of their own, and the prior changes
module enter and exit inside the base map equation's plogp terms. The teleport arithmetic the core
already had (one global class) was spread across the search. The closed form T_M(1 − W_M) /
(T − T_M)W_M was evaluated in five places: the move kernels, the module-term bookkeeping, the merge
pass's lambdas, the stack scorer, and the sub-search index rate. On top of that, the leaf input stripped
FlowCalculator's teleport part only to add it back per module, the sub-level slicing was copy-pasted in
three functions, and the CSR was built in four. A per-layer variant would have had to thread through all
of that. So the first PR moves boundary flow out of the search, and the prior itself is the second PR.
Whether the stacked hierarchy should also get its own owner is left open (#1371): three search
algorithms do stack surgery that a narrow API would not cover.

- **Step A, `ColumnarBoundaryFlow` (8174e52b), a pure move.** It holds aggregation, one slicer in place
  of the three copies, the index-rate transform and the flow-model flags. Bit-identical on 27
  configurations (codelength and tree body), +0.22% instructions on air30k `-N10`, +0.09% on word_assoc.
- **Step B, total rates (38eb58e9).** `ColumnarLevel::enter`/`exit` now hold the total boundary rates
  FlowCalculator stores, so the strip is gone. `aggregate` is the only place the closed form is
  evaluated. The teleport flow between a unit and a module, t_u W_M + T_M w_u, enters `deltaOld`/`deltaNew`
  and the merge crossing exactly where link flow does (`ColumnarBoundaryFlow::TeleportSums`), which is
  OO's formulation: no separate self-teleport term. The teleport kernels and `COL_TELE_INDEX_RATE` are
  deleted.
  - **Storing totals moves results only by rounding.** All 15 teleport configurations of the identity set
    are bit-identical to the tip at 9 digits when only the totals change (a build that keeps the
    link-only parent exit, below). On the 332-configuration snapshot set, 6 configurations move: four
    web-NotreDame and two wikispeedia `--recorded-teleportation` runs, within ±0.021% in bits, whose
    longer searches the rounding steers. Rescoring a partition gives the same codelength under the old
    binary, the new one, and OO (wikispeedia `-d --regularized`: 4.4079153 bits in all four combinations).
  - **Five sub-search entry points pass the parent's link-only exit (#1372, split out).**
    `refineLayerWithinGrandparent` (`grand.linkExit[G]`), `refineBottomWithinParents`, `splitTopModules`
    and `splitLevelModules` (two sites) hand a sub-search its parent's exit without the parent's teleport
    exit, so under recorded teleportation the sub-search prices its exit codeword too cheaply. The merge
    pass already adds it. Step B passed the total, since no link-only field was left, and that was every
    other result change. On the identity set the four affected rows got shorter: wikispeedia
    `-d --regularized -N1` −0.254% in bits, om3 E50k −0.019%. On the snapshot set it changed 31
    configurations, from −0.254% to +0.095% in bits, and −8.6% to +13.7% in seconds. All the extra time
    was in deep repair, which re-clustered more units: om2 E50k `-d --regularized -N1` 156,576 → 188,000
    (+20%), wikispeedia `-d --regularized -N10` 17,649 → 30,253 (+71%). om2 E50k `-N1` paid +12–14% in
    seconds for a codelength 0.00005% longer. The fix is therefore a search change of its own: this PR
    keeps the old value through `ColumnarBoundaryFlow::linkExit` (total exit minus the unit's teleport
    exit, 0c59ac59), and #1372 measures the fix alone, with a deep-repair stop under which the extra
    re-clustering pays for itself.
- **Step C, the move loop without teleport code (559d7fa1).** Step B cost +1.8% to +2.1% instructions
  on runs without teleportation, for identical work: identical output, identical `log2` calls
  (211,561,641 on word_assoc `-N5`), identical allocations (to 16 bytes). Hypotheses killed with builds:
  - The move loop's teleport queries are about 0.8 points of it. `moveLoop` now dispatches once to
    `moveLoopWith<Tele>`, and the teleport-free instantiation carries no teleport code.
  - Not the other teleport-state calls (removing all of them leaves +1.1%), not object size or heap
    layout (an 8-byte probe member on step A: ±0.04%), not loop padding (arm64 builds with
    `-falign-loops=4` byte-identical to the default), not `aggregate`'s added loop (+2.0% without it).
  - The rest is constant materialization. With the teleport kernel gone, the register allocator rebuilds
    the inlined `std::mt19937_64` tempering constants with `mov`/`movk` chains where step A loaded them
    with `ldr` (51 vs 19 `movk` in `moveLoop`). That costs instructions, not cycles.
  - **Time is code placement, not work.** Forcing 64-byte loop and function alignment on both arms
    reshuffles the per-configuration seconds: malaria `-N5` −1.19% → +2.42%, air30k `-N5` +3.79% →
    +1.12%, word_assoc `-N5` +0.11% → +1.08%. After step C, `timing.total_s` (min of 5) is −0.2% to
    −3.7% on seven of eight configurations and +1.15% on word_assoc `-N5`.
- **Instrument notes.** `/usr/bin/time` cycles and `timing.total_s` disagreed in sign on malaria `-N5`
  (+2.2% against −1.2%): process start and teardown are in the first, not the second. Single-run
  instruction counts are not deterministic on small runs either: step A on polblogs `-N2` read 330.1M
  and 339.1M in two runs. Use min-of-N for instructions below about 1G.
- **Snapshot (old tip `fe9a21c5` md5 `7b8bdfad`, new `0c59ac59` md5 `777c20da`; OO carried from #1369).**
  323 of 332 columnar configurations are bit-identical. The 9 that change all run under recorded
  teleportation, and rounding steers them: 6 move in bits within ±0.021%, and 3 keep the codelength with
  1 to 4 fewer zero-flow top modules. Instructions are at a median of −0.02% (5th–95th percentile −1.17%
  to +1.08%), and −0.52% on the 99 unchanged recorded-teleportation configurations. Seconds summed are
  −0.85% in the sweep and −2.30% with the 29 outliers re-timed (`columnar_wip/retime-outliers.py`). Two
  costs remain, both on wikispeedia `--recorded-teleportation`:
  - `-2d -N1` at seed 123 takes a 9.3% longer path to the same codelength. Over seeds 1–20 the
    instructions average −0.01%, and 8 seeds change in bits, from −0.0018% to +0.53% (seed 10 lands in a
    worse basin, as the old binary does at seed 123).
  - `-d -N10` costs +0.36% to +2.36% in instructions on 7 bit-identical seeds of 8. That cost is real
    and not located yet.

### F74 — The regularized-multilayer prior in the columnar engine (#828 PR 2) (2026-10-23)

Under `--regularized`, multilayer flow teleports within each layer. A module's teleport boundary is then
Σ_l T_{M,l}(W_l − W_{M,l}) out and Σ_l (T_l − T_{M,l})W_{M,l} in (OO:
`InfomapBase::aggregateFlowValuesFromLeafToRoot` and `RegularizedMultilayerMapEquation`). FlowCalculator
stores all of it in the per-layer fields and leaves the global teleport flow at zero, so `-C` had no prior
at all. It optimized a different objective and reported that objective's codelength. Scored under the
prior, the old engine's partitions were 1.0% to 475% longer than it reported (DanioRerio `-N10`: 1.770
reported, 10.175 scored), and the gap had nothing to do with search quality.

- **Design, on #1373's boundary-flow class.** `ColumnarBoundaryFlow::TeleportKind` is none, global or
  layered.
  - Levels carry a per-unit CSR of per-layer teleport sums: one entry per leaf, merged by `aggregate`
    (counting sort, O(entries)) and carried by `slice`. `aggregate` adds the per-layer closed form.
  - `TeleportSums` keeps the live per-(module, layer) sums: a dense table up to 2^20 cells, a hash keyed
    (module, layer) beyond. A leaf's teleport flow to a candidate module is one table read, so the move
    loop stays O(1) per candidate. The merge pass's module–module query iterates the layers (4–9 here).
  - `moveLoopWith` is templated on the kind, and the global and no-teleport bodies are unchanged.
  - Sub-optimizers now inherit the whole `ColumnarBoundaryFlow` instead of (recorded, total) arguments,
    so per-layer totals reach every sub-search.
  - `linkExit` (the deliberately link-only parent exit, #1372) subtracts the per-layer teleport exit.
- **Exact against OO.** On 8 of 9 multilayer networks (two toys, EU airlines, aucs, StarWars,
  DanioRerio, Jelena's synthetic 0% and 50%), each engine scores the other's partition at 0 relative
  error. Malaria is 8e-9 apart. The by-layer partition, where every teleport step stays inside its
  module, shows the same gap on the tip, and plain malaria agrees exactly, so the gap is in the
  regularized multilayer *link* flow, not the prior (#1374).
- **Undirected multilayer leaves.** The stored link part of a leaf's enter/exit is its in-flow and
  out-flow, not (in + out)/2 as for undirected first-order input. Both engines agree on this. The leaf
  contract test checks it and says why.
- **Search against OO** (`--regularized`, seed 123): shorter on malaria (−0.235% in bits at `-N10`, at
  −45% in instructions), StarWars (−0.087%), DanioRerio (−0.044%), aucs `-2`/`-N1` and Jelena 50%. Equal on
  the toys and EU airlines. Longer on aucs `-N10` (+0.082%) and Jelena 0% `-N10` (+0.010%). Against the old
  engine it does less work on most rows (malaria −3% to −9% in instructions, EU airlines −10% to −45%).
  It does more only on single-trial rows where it finds a far shorter partition: Jelena 0% `-N1` +32% for
  −5.0% in bits.
- **Two defects found while measuring, both filed.** #1374 is the malaria link-flow gap above. #1375: the
  old arm crashed on 6 to 8 of 10 aucs `-N10` runs with SIGTRAP in malloc. ASan traced it to
  `splitLevelModules` seeding its piece-level move loop with uncompacted level-(k+1) module ids, where
  emptied modules survive as gaps, so a parent id could reach `nPieces` and every per-module array
  overran. It predates #1373 and #828. The new arm does not reach it on aucs, but the bug is general.
- **Snapshot instrument.** The 332 configurations of the set are bit-identical, at a median of +0.06% in
  instructions. Another job held the machine at load averages of 57 to 388 during the re-timing and the
  multilayer table, so their seconds are load, and instructions carry the comparison. A re-timed om7 E50k
  `-d -N10` took 24 s, against about 6 s in the sweep.

### F75 — The level split seeded its piece move loop past its slots (#1375) (2026-10-23)

`splitLevelModules`' recombine aggregates a level's pieces into a move level with one module slot per piece,
then seeds the move loop with `pieceParent`, the pieces' level-(k+1) module ids. Earlier splits can empty a
level-(k+1) module without renumbering, so those ids have gaps. With enough gaps a parent id reaches
`nPieces`, and `seedAssignment` → `moveUnit` writes past every per-module array of the move level. aucs at
the tip before #828 reached it at `k=1` with 2 pieces and a parent id of 2.

- **Fix.** Seed with ids compacted in first-seen order whenever the largest id would overrun. Only the
  grouping matters: `remap` compacts the move loop's result anyway, and the grandparent votes still read
  `pieceParent`. The fast reject compares against the seed actually used. A run that never overruns takes
  the old path, apart from one copy of `pieceParent` and a max scan per recombine. Instructions over the set
  are a median −0.01%.
- **How often it fires.** Never in the snapshot set: a probe build that prints on every compaction ran all
  332 columnar rows at seed 123 without one. Small inputs need `-N10`: no `-N1` run of `examples/networks`,
  jazz, lazega, ninetriangles, aucs or StarWars at seeds 1–200 compacts, and at `-N10`, seeds 1–60, only aucs
  does, on 10 seeds. #828 moved aucs `--regularized` off the path (no seed of 1–60 compacts), but plain
  `-C -N10` still compacts on those 10 seeds. On the tip, 6 to 7 of those 10 crash per pass (SIGTRAP, SIGBUS,
  SIGSEGV), and AddressSanitizer reports a `container-overflow` in `moveUnit` on all of them, including the
  ones that complete.
- **A test that knows when it stops testing.** #828 is a live example of how a search change silently moves
  a reproducer off an internal path. So the fix counts compactions in `g_hSplitSeedCompactions`, beside the
  other split counters (printed by `COL_HSPLIT_STATS`), and the test asserts the counter moved. Its input is
  34 of aucs's 1,239 links, from a greedy reduction that kept every removal after which some seed in 1–10
  still compacts at `-C -N10`. On the tip, AddressSanitizer reports the overrun on that input at seed 1, and
  CI's sanitizer job runs the test.
- **Snapshot.** All 332 configurations are bit-identical; instructions have a median of −0.01% (5th–95th
  percentile −0.70% to +0.21%), and seconds summed are −0.57%. The 16 rows more than 10% slower in the sweep
  re-time as noise: instructions −0.18% to +0.04% as the minimum of 5. The two worst, at +4.66% and +3.92% in
  seconds, read −0.01% and +1.89% as the minimum of 10.

### F76 — Sub-searches get the parent's total exit; the five sites are two different things (#1372) (2026-10-23)

Under recorded teleportation, five sub-searches that re-cluster inside a parent module were handed the
parent's exit minus its teleport exit (F73, `ColumnarBoundaryFlow::linkExit`). They now get the stored
total, and `linkExit` is gone. #1372 asked for the fix to come with a deep-repair stopping rule under which
the extra re-clustering pays for itself. The measurement says no stopping rule can do that, and that
"the sub-search's exit" means two different things across the five sites.

- **Two kinds of site.**
  - **Nested-level sites:** `refineLayerWithinGrandparent` (gated on the true codelength) and
    `refineBottomWithinParents` (not gated). The sub-search result becomes a real level, and the hierarchical
    codelength codes the parent's codebook with its total exit, so the total is simply the right value.
  - **Proposal sites:** `splitTopModules` and `splitLevelModules` (two sites). The sub-search only proposes
    pieces, which a recombination keeps only if the true codelength improves. Neither exit value is the
    objective the pieces are judged by, so the exit there is a heuristic: it sets the granularity of the
    proposals through the sub-index codebook, `plogp(exit + Σq)`.
- **Attribution** (a build per kind of site, on the 33 configurations the full fix changes):
  - **Proposal sites:** 29 of the 33, including wikispeedia `--regularized -N10` −0.046%, om3 −0.019%, the
    om2 E50k cost and om2 E50k `-2d -N10` +0.095%.
  - **Nested-level sites:** 4, all from `refineLayerWithinGrandparent` (single-site builds):
    - wikispeedia `-d --regularized -N1` −0.254% in bits;
    - web-NotreDame `-d --recorded-teleportation` +0.045% in bits, at −3% to −7% in instructions;
    - om2 E100k `-N1` −0.001% in bits;
    - +7% in instructions on wikispeedia `-d --regularized -N10` for no change in bits, spent in deep repair
      on gated sub-searches whose results are rejected.

    `refineBottomWithinParents` moves none of these four configurations.
- **Why no stopping rule pays for om2 E50k.** On `--regularized -N1`, `-d` and `-2d` alike, the two-level
  deep repair starts from the same codelength in both arms and ends in the same basin (7.563584 old,
  7.563588 new). The old arm takes 6 fresh derivations (156,576 units re-clustered), the new one 9 (188,000):
  - The new arm's first derivation buys 4.3e-3 bits against 7.6e-3, so it needs more rounds.
  - Its rounds 6–8 each clear the yield bar (`kFreshYieldPerNetwork` × L × share re-clustered) 1.5 to 2.6
    times over, so by the rule's own measure they pay.
  - A bar high enough to cut them, 3e-4, stops the new arm after round 5 and leaves about 0.044% in bits
    behind.

  The cost is in proposal quality per round, not in when to stop. Daniel accepted it for this issue: the
  trade-offs that matter are on the normal networks, and there wikispeedia gains everywhere.
- **Snapshot.**
  - **Teleportation runs:** 33 of 121 change and 88 are bit-identical.
  - **The 211 configurations without teleportation:** all bit-identical, with instructions at a median of
    −0.02%.
  - **Seconds** summed over the set: −0.41%.
  - **Bit-identical but more work:** om8 E50k `--regularized -N1` takes +3.6% to +4.1% in instructions.
  - **Regularized multilayer (feature build):** 5 of 27 change. aucs `-N1` −0.132%, malaria −0.060% and
    −0.009%, Jelena 50% `-N1` +0.016%.

### F77 — The stacked hierarchy gets its own value type; its misfits were missing stack operations plus the search engine used as a library (#1371) (2026-10-23)

#1371 asked whether the stacked hierarchy (`m_hierLevels`, `m_hierAssign`, snapshots, level insertion) should
leave `ColumnarTwoLevel`, which of the nine stack operations the issue listed should become an API, and how
that keeps room for search algorithms in the style of deep repair and level splits. The issue's map was taken
at `fe9a21c5`. Re-mapped on `fd41270c`, after #1373 moved aggregation and slicing into `ColumnarBoundaryFlow`,
the stack code did four things: group units by ancestor and stitch local assignments back, write the stack,
snapshot it, and keep state derived from it.

- **The three algorithms that did not fit a narrow store API split into two kinds.**
  - `splitLevelModules` and the top split / leaf retune need stack operations the narrow API lacked: edit
    several assignments, re-aggregate everything above with the module counts kept (operation 3), and restore
    only what was touched. An undo journal gives the partial restore without the operator naming the levels.
  - `mergeLeafModulesWithinParents` is an ordinary client. Its private adjacency state never touches the stack
    until its final two writes.
  - Running the optimizer's own move loop on a temporary piece level (operation 9) is not a stack operation at
    all. `moveLoopWith` reads no stack member. Its tie to the stack was only that both live in one class: shared
    scratch (`m_lvlOwned`, `m_module`) and four ambient mode flags, written 26 times and left set by the
    operators, harmless only because every move-loop entry sets them first.
- **`ColumnarTwoLevel` already plays two roles.** Every sub-search constructs one and uses only `buildFromLevel`,
  `optimizeTwoLevel`, `leafTopModule` and `numTopModules`, never its stack (the subcluster helper, the layer and
  top refines, the up-build, and the regroup probe). The hierarchy role calls into the search role only for
  sub-searches (operation 1) and operation 9.
- **Snapshots came in four variants, not three.**
  - Whole-stack copies in the drivers.
  - One gate lambda copied verbatim in `coarsenModules` and `refineHierarchy`. It copied every assignment and
    upper level before each step, also when the step changed nothing (the merge on the base objective).
  - Partial saves in retune, the top split and `splitLevelModules`. The first two reverted by re-aggregating
    level 1 from the leaf network, one O(leaf links) aggregation per rejected attempt.
  - The move-out-and-back of `oneLevelCodelength`, which existed because corrections priced a stack through the
    optimizer (`hierarchicalCorrection(const ColumnarTwoLevel&)`), so a candidate had to be installed as the
    live stack before it could be priced.
- **Derived state and hidden parameters.** `m_numTopModules` meant the two-level K to sub-search callers and the
  stack's top size everywhere else (29 writes). `m_leafTop` was the up-build's input, set by its callers.
  #1375 was a stack state (empty module ids kept by operation 3) that a later consumer did not expect.
- **The paths put to Daniel.** (1) The stack type only, operators staying in `ColumnarTwoLevel`. (2) A split by
  role: `ColumnarTwoLevel` keeps the move loop and the two-level search and gains a public "move on this level"
  call, and a hierarchy class owns the stack, the operators, the drivers and the per-run caches. (3) A
  composable core: problem, move search, two-level search, stack, and operators as free functions. The
  recommendation was (2). Its boundary is the one the code already has, and it leaves `moveLoopWith` where it
  is. (3) would move the hot path, where F73 showed that a change doing no extra work can still cost +2%
  instructions. Step 1 of every path is the same stack type.
- **Decision (Daniel).** Path 2, "if it keeps the flexibility not only in mixing current search functions but
  also new functions currently not available", and "small building blocks that can be mixed easier if they
  don't add cost". So the stack API is the full rectangular edit set, including the edits no search uses yet,
  and the building blocks are public and cost nothing when unused.
- **Sub-PR 1: `ColumnarStack` (`src/core/ColumnarStack.{h,cpp}`).** A value bound to the leaf network and the
  flow model, with every module level the aggregate of the level below:
  - Edits: `setFlat`, `setFromLeafPaths`, `pushLevel`, `setModules` (with or without the new modules'
    parents), `setParents`, `reaggregateFrom`, and `insertLevel` / `removeLevel` for search functions that
    change the depth, which no search does yet.
  - Checkpoints over an undo journal: the first write to a slot after a checkpoint moves its old value aside,
    and rollback moves it back, so a tentative step copies nothing. Checkpoints nest, so a tentative step can
    contain gated steps. An edit that changes the number of levels saves the whole stack once (module levels
    only).
  - Copies are plain values without the leaf network, which is how the drivers keep candidates.
  - In `ColumnarTwoLevel`: `gatedStep` is the one accept/revert policy (it replaces the two gate lambdas and the
    hand-picked saves). `scoreStack` prices any stack without installing it, and corrections read a
    `ColumnarStackView`. `buildHierarchyFromBottom` takes its bottom as an argument, and `m_numTopModules` is the
    two-level result only.
- **Two bugs the new tests caught before any run did.** `buildFromLeaves` sets up its leaf network without
  `initLeafContext`, so its stack was never bound: the columnar contract tests of the lifecycle and partition
  suites crashed in `aggregate` on a null leaf level. The unit test of `removeLevel` at the top level erased an
  assignment past the end (the top's incoming assignment is the last one, not slot k). Neither reached a
  shipped binary.
- **Bit-identity.** `columnar_wip/bench-identity.py` runs every columnar row of the snapshot set once per arm
  and compares the codelength and the body of every `.tree` file a run writes (`_states.tree` included). After the
  rebase onto #1378, all 332 rows are identical between the tip `cc9560af` (md5 `64f033ed`, the same bytes as
  #1378's new arm) and this PR's `d04ac472` (md5 `75854716`), and so are the 33 feature-build configurations
  (multilayer input under `--regularized`, and `--lossy`). Before the rebase, the same held against `fd41270c`.
- **Snapshot.** Instructions over the set: median −0.10%, 5th–95th percentile −1.19% to +0.05%, and every row
  beyond ±1% is a run under 0.15G instructions. Seconds summed +0.06%. The 20 rows more than 10% slower re-time as
  noise: instructions −0.49% to −0.01% and seconds −5.9% to +2.8% as the minimum of 5. The three slowest above 2 s
  read +0.87%, −0.13% and +0.37% as the minimum of 10.
- **Instrument note: one sweep run of a 30–60G configuration is not an instruction measurement.** A first sweep,
  against `fd41270c` before the rebase, read om8_N256_E50k `-2d -N10` at +1.15% and om4_N256_E100k `-2d -N10`
  at +0.43%. Two more runs per arm put them at
  −0.14% and −0.03% as the minimum of 3, with the old arm alone spanning 30.50G–30.54G and 63.90G–64.05G.
  `/usr/bin/time -l` counts the kernel's instructions too, so memory pressure from other jobs (page compression)
  lands in a single run. The rule F73 set for runs under 1G holds above it too under load: minimum of N.
- **Next.** Sub-PR 2 is the split by role: `ColumnarTwoLevel` keeps the move loop and the two-level search behind a
  public "move on this level" call, and a hierarchy class owns the stack, the operators, the drivers and the
  per-run caches, with the hidden member parameters (`m_externalSeed`, `m_forceHSplit`, `m_refineSweep`,
  `m_superAggLimit`) turned into arguments.

### F78 — The columnar engine splits into a search and a hierarchy class; the move loop becomes a building block and the hidden parameters become arguments (#1371) (2026-10-26)

Sub-PR 2 of the split by role Daniel picked for #1371 (F77), on top of the `ColumnarStack` value type (#1379).

- **What moved.**
  - `ColumnarTwoLevel` is the search: the problem (leaf network, flow model, objective corrections), the move loop
    and the two-level search.
  - `ColumnarHierarchy` (`src/core/ColumnarHierarchy.{h,cpp}`) owns a root `ColumnarTwoLevel` and the
    `ColumnarStack`. It holds the operators, the drivers, the dissolve, the scoring and the per-run caches.
  - InfomapBase drives the hierarchy and configures the search through `search()`.
  - `ColumnarMapEquation.cpp` goes from 2,959 to 1,261 lines, and `ColumnarHierarchy.cpp` has 1,698. The move loop's
    code did not move.
- **Operation 9 as a building block.** `ColumnarTwoLevel::moveUnits(level, seed, leafToUnit)` and
  `moveLeaves(seed)` run the move loop on any level, starting from any assignment.
  - The corrections that can move modules see the units through the given leaf → unit map, or stay out of the
    loop without one.
  - The top split, the level split and the leaf retune used to set the four mode flags by hand before entering
    `moveLoopWith` (F77). They now call these instead.
- **Hidden parameters become arguments.** Four member variables carried one operator's mode into another:
  - `m_externalSeed`, set by `optimizeFromSeed` and read by the top split and the merge;
  - `m_forceHSplit`, set around one `coarsenModules` call and read by its split mode;
  - `m_refineSweep`, set per sweep and read by the partial-seed builder;
  - `m_superAggLimit`, set per up-merge strategy and read by the up-build.

  Each is now an argument of the operator that reads it, with a default that keeps the other callers as they
  were. An operator's result depends only on its arguments and the stack.
- **What the split exposed.**
  - `ColumnarHierarchy` deletes its copy operations: its stack points into its own search's leaf network, so a
    copy would point into the original.
  - The hierarchy wrote the search's two-level result (`m_leafTop`, `m_numTopModules`), and nothing read those
    writes.
  - Moved code with local variables named `seed` and `flow` shadowed the new accessors and failed to compile, so
    it calls `m_search.seed()` and `m_search.flow()`.
  - A scripted edit turned the `\n` escape in a `COLUMNAR_DEBUG` `fprintf` into a real newline. Compiling the
    debug variant caught it.
- **Bit-identity.** All 332 columnar configurations of the snapshot set, and the 33 feature-build
  configurations, are identical after each commit (against `fd41270c`, before the rebase). They are also identical
  at the head: the tip `45fe4995` (md5 `75854716`, the same bytes as #1379's new arm) against `eb634554` (md5
  `66de890a`).
- **Snapshot.** No codelength moves.
  - Instructions: median −0.02%, 5th–95th percentile −0.74% to +0.06%. The 267 runs above 1G instructions range
    from −0.22% to +0.18%.
  - Seconds summed: −0.22%. Of the 167 rows above 1 s, the median reads −0.47% in seconds; 26 read more than 2%
    slower and 36 more than 2% faster.
  - The one row more than 10% slower, om5_N256_E50k `-d -N10` (+19.4% in seconds), re-times at −0.50% in seconds as
    the minimum of 5. The four rows above 2 s that read more than 5% slower re-time at −1.87% to +0.16% in seconds as
    the minimum of 10, with instructions within ±0.01%.
  - The risk named before the sweep did not show at this resolution. F73 showed that code placement alone moves
    single configurations' seconds by ±2–4%, and 1,700 lines left the move loop's file.
- **Instrument note: the session moved, not the code.**
  - The old arm is the same bytes as #1379's new arm. Here it ran median −7.4% in seconds (summed −10.7%) against
    #1379's session, with instructions equal (median −0.04%).
  - The OO seconds are carried, so every OO-vs-columnar gap in seconds widened by that much. The prose under the
    OO tables had quoted older percentages than its own cells: word_assoc (pref.) "−17%" against a cell of −33.6%
    in #1379's snapshot, and air30k `-2` "+9.1% in this sweep" against −9.4%. It now quotes the current cells.
    air30k `-2` still costs more than OO: +43% in instructions, which do not depend on the session.
  - A cold first run counts too: a binary's first run after its build read −76.63% in instructions on a
    sub-millisecond example. Re-run alternating, the minimum of 6 reads −0.29%.
- **Next.** #1381 (the `columnar_wip` cleanup), then #1387, per-grandparent acceptance in
  `ColumnarHierarchy::refineLayerWithinGrandparent`, built on the stack's checkpoints.

### F79 — Per-grandparent acceptance in the within-grandparent refine: the issue's premise did not hold, the gain is on deep hierarchies, and the cost was scoring (#1387) (2026-10-26)

#1387 proposed keeping or undoing each grandparent's new partition separately in `refineLayerWithinGrandparent`. Its
grounds were two effects F76 traced to the function: wikispeedia `-d --regularized -N10` at +8.35% in instructions, and
web-NotreDame `-d --recorded-teleportation` at +0.045% in bits. It asked for a probe first.

- **The probe.** A throwaway build scored each changed grandparent's new partition alone (checkpoint, `setModules`,
  `scoreStack`, rollback) and fingerprinted every sub-search's input.
  - On the issue's two rows, every call is accepted (5 of 5 each), and no sub-search repeats an earlier input.
  - On wikispeedia the function takes 0.09 s of a 0.74 s run, and every changed grandparent improves. So the +7%
    instructions F76 attributes to this site is not the function's own rejected work. F76 places it downstream, in
    deep repair.
  - On web-NotreDame with recorded teleportation, every accepted call carries 39–59 grandparents that got worse,
    +0.00007 to +0.0007 bits per call.
- **Separability holds.** Over 209 calls on 30 configurations, the per-grandparent changes sum to the whole layer's
  change within 4e-10 bits, under `--regularized`, metadata and recorded teleportation. Of the 209 calls, 28 are
  rejected. Keeping the improved grandparents of rejected layers recovers at most 0.005 bits. Undoing the worse
  grandparents of accepted layers recovers up to 0.13% of L per call (powergrid).
- **What it buys** (final codelength, 44 configurations: the `-C -N10` and recorded-teleportation `-N10` rows).
  - The overlapping family at 50k links: om8 −0.214%, om6 −0.149%, om7 −0.136%, om5 −0.124%, om3 −0.122%, om4
    −0.041% in bits.
  - powergrid −0.028%, and web-NotreDame with recorded teleportation −0.005%.
  - The issue's own rows barely move: wikispeedia 0, web-NotreDame with recorded teleportation −0.005%.
- **web-NotreDame `-C -N10` +0.115% in bits is the luck of one seed.** Over 5 seeds the finals are +0.115%, −0.029%,
  −0.029%, +0.002% and −0.128% (mean −0.014%). At every seed, the mean over the 10 trials of the post-dissolve price
  (`trialDissolveReach`) is lower with per-grandparent acceptance. The reported number is the best of the trials
  after the dissolve, and at seed 123 the old arm's best trial dissolved 0.036 bits against the new arm's 0.028.
- **Under L\* (`--non-redundant`) the best trial gets worse on web-NotreDame (#1392).**
  - The final is worse at 4 of 6 seeds, mean +0.126% in bits.
  - The trial mean improves at 3 of 3 seeds checked (6.2520 → 6.2445, 6.2397 → 6.2345, 6.2429 → 6.2361), but the
    best of 10 is worse at all 3 (6.2079 → 6.2216, 6.2131 → 6.2203, 6.2083 → 6.2214).
  - An unverified hypothesis: L\* is scored only at the gates, and the old whole-layer step accepted packages that
    held grandparents better in L but worse in L\*.
  - L\* elsewhere gains at every seed: powergrid −0.664% and netscience −0.308% (5 of 5). Daniel kept the change for
    L\* too.
- **The cost was scoring.** Per-grandparent acceptance alone took instructions summed over the 44 configurations to
  +0.98%, om8 +16.7% and om7 +17.8%. The refine scored the stack before and after its layer, and the gate scored it
  again. On memory networks, 79% of a scoring is `MemCorrection::hierarchicalCorrection`'s hash map (#1388).
  - Scoring each stack version once (`ColumnarStack::version`) and reusing leaf-partition-only corrections while the
    leaf partition holds: −1.37% summed, bit-identical.
  - The remaining cost on om8 is search: accepted steps dirty their neighbours, so more sweeps run.
- **The 8 s on web-NotreDame `-C -N10 -d`.**
  - The function is 40.6% of the run's samples, and 87% of that is the per-grandparent sub-search: the inner two-level
    search 54%, `fineTuneLeafTop` 27%, `consolidateToNextLevel` 5.6%.
  - Of the re-sweeps' grandparent visits, many are "stale": the content is exactly what the previous refine of the
    layer left. On om8 that is 318k of 541k visits, costing 1.84 of the function's 3.84 s; on web-NotreDame 1.30 of
    7.44 s. 4% of stale visits change something.
- **Cuts measured** (same 44 configurations; bits are the mean over the rows that change, instructions summed).
  - Skip only grandparents a previous *re-sweep* left: om8 +0.024% and om7 +0.005% in bits, for om8 −14.3% and om7
    −15.7% instructions, −1.17% summed. **Adopted.**
  - Skip every stale grandparent: 9 rows worse, mean +0.046%, max +0.105% (powergrid), for −2.61% summed (netscience
    −25%, om6 −16%, web-NotreDame −8%). Open in #1390.
  - The same for the leaf layer only: 9 rows worse, mean +0.038%, max +0.071%, for −2.24% summed (web-NotreDame
    −8.2%). Open in #1390.
  - Partial seed on a layer's first refine: 11 rows worse, mean +0.148%, max +0.320%, for −0.78% summed. Rejected.
  - No fine-tune in the sub-search: 10 rows worse, mean +0.264%, max +0.599% (malaria). Time not measured (#1391).
- **Snapshot** (#1389; old = tip `125b9084`, new = `2f849feb`).
  - Codelength changes on 47 of 332 rows: 33 lower (mean −0.144% in bits), 14 higher (mean +0.050%).
  - Instructions: median 0.00%, 5th–95th percentile −1.79% to +2.66%, summed −0.29%. Seconds summed −0.32% in the
    sweep, and −1.35% over the 47 changed configurations as the minimum of 5.
  - Five more seeds hold every gain. Worse at seed 123 by more than 0.1%: L\* web-NotreDame (above), `-C`
    web-NotreDame (the dissolve's pick, mean −0.014%), and air30k (meta) `-N1` +0.105% (mean +0.065% over 6 seeds,
    worse at 2).
  - Single trials cost more where the search finds more. At seed 123 om7_N256_E50k `-N1` reads +23% in instructions;
    over 5 more seeds the mean is +2.7%, for −0.27% in bits.

### F80 — Master sync through 2.16.0: the converged flow moves every directed `--regularized` row, and #1367's undirected link view replaces the branch's count-once copies (2026-10-27)

Nine master commits (#1339, #1384, #667, #1386, #1395, #1367, two dependency bumps and the 2.16.0 release), merged
as `15b573ff` on tip `3f6328c6`.

- **`FlowCalculator.cpp` merges without a conflict, and the merge is also right in meaning.** Master's #1395 replaces
  the three power-iteration loops with one driver, `iterateToStationaryFlow`. That includes the regularized multilayer
  loop, which here runs #828's per-layer prior. The driver mixes `flow` between steps (Anderson acceleration), so a
  step must derive everything from the flow it reads. The multilayer step does: it rebuilds `unrecordedInterFlow` and
  `layerTeleFlow` from `nodeFlow` every time. The driver never mixes the last step. So the code after the loop reads
  the last step's teleport flow next to that step's own output, as master's loop does, and the two differ by no more
  than the stopping error.
- **#1367 conflicts with the branch's own copies of #1203/#1264.** The branch had made the entropy correction's
  divisor a static function both engines call (`BiasedMapEquation::entropyBiasTotalDegree(network,
  undirectedLinks)`). It had also moved variable Markov time into `FlowCalculator::applyVariableMarkovTime`. Both
  counted an opposite-link pair once through `isReverseOfLink` / `sumUndirectedDegree`. Master now builds the
  undirected link view (`StateNetwork::useUndirectedLinkView`) before the flow. So both read `sumDegree()`, and the
  helpers and `countsUndirectedLinks` are gone. The InfomapBase variable-Markov-time hunk resolves to the branch,
  where that block is retired.
  - **Probe:** ninetriangles with every link split in half and listed both ways, against the same links summed.
    Scored with `--no-infomap -c` under plain, `--entropy-corrected`, `--variable-markov-time`, `--regularized` and
    `--markov-time 2`. Both inputs give the same codelength in both engines, old and new, and equal master
    `fad4a5e1`'s OO.
- **The view must drop the coded link flow.** The branch keeps a Markov-scaled copy of the link flow
  (`m_codedLinkFlows`, F72 addendum) sized to the CSR. Every other CSR rebuild clears it; the view's compaction and
  `restoreEnteredLinks()` now do too. Python round trip, one network run undirected, then directed, then undirected,
  under `--markov-time 2` and `--variable-markov-time`, both engines: each run equals a fresh run (8, 10, 8 links).
- **#1374 closes.** Both engines score malaria's by-layer partition at 8.264076185620 bits, 6.9e-15 apart. The
  converged flow takes 192 accelerated steps to an error of 6.6e-16. At the old 400-step cap the error was 5.4e-6, and
  the engines were 1.1e-7 apart.
- **Each changed row was reproduced from the old binary before attribution:**
  - **#1395:** `--max-flow-iterations 200000` on the old binary gives the new codelength exactly.
    - wikispeedia `-C -d --regularized -N1`: 3.204763817 bits, 21,953 plain steps against 444 accelerated.
    - air30k `-C -d --regularized -N1`: 5.650152296, 5,735 steps against 429.
    - om6_N256_E50k `-C -d --regularized -N1` comes to 1e-9 bits: plain to 1e-15, against the floor stop at 2e-14.
    - om7_N256_E100k's plain iteration never reaches 1e-15: the old binary runs to the 200,000 cap. The new driver
      stops at the floor after 168 accelerated steps.
  - **#1367:** the old binary on air30k with each opposite link pre-summed gives OO `-N10` 5.392254971 at 97.7G
    instructions. That is the new binary's run on the original input, exactly. Columnar air30k does not move.
  - **#1339:** EU airlines' layers are 1, 2, 4 and 21. Renumbered 1–4, the old binary gives the new 7.3355502981 in
    both engines, with the same 191 flow steps.
- **Cross-scoring the rows that got worse.**
  - Feature-build malaria at `-N10` (+0.0002% in bits, both engines): the old partition scores exactly the new number
    under the converged flow. Same partition, objective moved.
  - OO malaria `-N1` (+0.0055%) and OO air30k `-d --regularized` (+0.0011%): the converged flow alone takes the old
    partition −0.033% (air30k). OO's search then lands +0.034% above it. These are OO trajectories, under 0.1% in bits.
- **The cost of a converged flow.** It is concentrated on single-trial `--regularized` runs: wikispeedia `-N1` +28% /
  +37% in instructions (0.07–0.09 s runs, now 0.13–0.14 s), air30k `-d -N1` +7.3%. Those come with −27% and −0.022%
  in bits. om6/om7 `-N1` pay +2.8% to +4% for ≤0.0003% in bits.
  - The extra flow steps on air30k run at much lower IPC than the search: +7.3% in instructions read +29% in seconds.
  - Floor-stopped flows got cheaper: planted `--regularized` controls −18% to −25%, malaria −10% to −24%.
  - StarWars (feature build) is the one bit-identical network that costs more: +2.2% to +9.5% in instructions. Its
    flow stopped at the cap at 9.5e-13 and now converges in 523 plain steps. It decays at 0.946 per step, just under
    the 0.95 that switches acceleration on.
- **OO cells are measured now, not carried, and two seconds cells turn around.** word_assoc (pref.) `-2`: columnar is
  +17% in seconds against OO, +13% in instructions. Earlier snapshots read −24% against a carried 5.22 s; the same
  OO measures 4.54 s now. air30k `-2`: +23% in seconds, against a carried −10.8%. The instructions were the same
  before.
- **Python suite: two SIGINT tests are load-sensitive.** `test_interrupt.py`'s two tests timed out (30 s) in two
  full-suite runs, under machine load (the suite took 133 s). They passed in a third full run (55 s), alone, and in
  every order bisection. #1395's session saw the same on master, and #1369's test plan records them failing "only in
  the local sandbox". Not introduced here, and not reproduced on demand.

### F81 — The refine's follow-ups: memory scoring without a hash map, leaf-layer skips from the first sweep, one fine-tune pass on re-sweeps; and what per-grandparent acceptance costs web-NotreDame under L\* (#1388, #1390, #1391, #1392) (2026-10-27)

Three changes, measured as experiment arms on top of the 2.16.0 sync (`d225e812`), seed 123: the 59 `-N10`
configurations (29 `-C`, 15 `--regularized` and recorded-teleportation, 15 L\*), the 44 `-C -N1` ones, and the 28
family `--regularized` rows that repeat no `-C` row. Instructions retired, summed; codelengths per row.

- **#1388: the hash map was kept for its summation order.** `MemCorrection::hierarchicalCorrection` built an
  `unordered_map` keyed by (module, physical node) on every scoring, and its comment kept that form "since the
  summation order is part of the reported number". That is bit-identity used as a constraint, which has no value in
  itself (CLAUDE.md now says so). The leaves are now grouped by physical node once, and each physical node's flow per
  module is summed in a dense per-module scratch.
  - Bit-identical at the printed 10 digits on all 131 configurations (and on the 59 `-N10` ones on the old base).
  - Instructions summed −1.33%. The overlapping family at 50k links: −5.0% to −5.7% at `-N10`, −5.3% to −6.3% at
    `-N1`. Every row above 0.3G instructions without a memory correction lies within +0.53%.
- **#1390: which stale grandparents to skip.** Against #1388 alone:

  | rule | `-N10` instr | `-N10` rows worse in bits | `-N1` instr | `-N1` rows worse in bits |
  |---|--:|---|--:|---|
  | A: every stale grandparent | −2.81% | 12, mean +0.043%, max +0.105% | −1.40% | 11, mean +0.049% (2 better) |
  | B: A on the leaf layer only | −2.51% | 12, mean +0.035%, max +0.071% | −1.85% | 10, mean +0.038% (3 better) |
  | N: only grandparents the first sweep left unchanged | −1.09% | 8, mean +0.032% | −0.27% | 9, mean +0.026% (3 better) |

  B dominates A on single trials (more instructions saved for fewer bits) and is close to it at `-N10`. No row
  under B is more than 0.1% worse in bits. **Adopted (Daniel).** The family `--regularized` rows do not move under any
  rule.
- **#1391: the sub-search's fine-tune.**
  - Old base, 59 `-N10` configurations, against #1388 there: no fine-tune −5.69% summed, but 11 rows worse (mean
    +0.149%, max +0.279% web-NotreDame). Fine-tuning only the leaf layer −0.60% (max +0.195%), only interior layers
    −4.94% (max +0.229% malaria), only grandparents of at least 30 or 150 units −1.22% and −2.19% (max +0.202% and
    +0.294%, om7_N256_E50k): all a worse ratio than one pass.
  - One pass everywhere: −2.09% at `-N10` for a net +0.002% mean in bits. But om2_N256_E100k `-d -N1` is worse at 6
    of 6 seeds: +2.98% at seed 123 (7.1447 → 7.3575 bits, 3 → 901 top modules), +0.006% to +0.1% at the others.
  - It is the first sweep's pass. Capping only the winner's tune, leaving the collapsed-winner comparison's runner-up
    at full, reproduces it exactly. Capping only re-sweeps leaves om2_N256_E100k identical at all 6 seeds.
  - One pass on re-sweeps, against #1388: `-N10` −0.63%, 7 rows worse (mean +0.008%), 3 better (mean −0.016%);
    `-N1` −0.65%, 4 worse (mean +0.010%), 7 better (mean −0.009%). On the 14 family `-d -N1` rows over 6 seeds,
    −1.35%, 29 worse (mean +0.010%), 35 better (mean −0.013%). **Adopted.**
  - B on top of it: `-N10` −2.15%, `-N1` −1.35%. Both together against #1388: `-N10` −2.77% for 12 rows worse (mean
    +0.039%, max +0.076% powergrid); `-N1` −1.99% for 10 worse (mean +0.038%) and 3 better.
- **#1392: per-grandparent acceptance removes partitions the next layer builds on; L vs L\* explains less than
  half.** web-NotreDame `-C --non-redundant -N10 -d`, seed 123.
  - Trials pair up across arms (trial i runs on seed 123 + i). With per-grandparent acceptance 8 of 10 trials
    improve, but trial 3, the old arm's best, gets worse: 6.2079 → 6.2220 bits before the dissolve, 6.1886 → 6.2090
    after. `--seed 125 -N1` reproduces it alone.
  - The arms split at the first refine call: sweep 0, the leaf layer, 3143 grandparents, 1467 better and 584 worse
    (+0.0044 bits). The whole-layer rule keeps the 584; the next layer's refine then gains 0.0184 bits against 0.0061,
    and the trial's refine 0.164 bits against about 0.12.
  - 255 of the 584 are better in plain L. Keeping a grandparent that is worse in L\* but better in L (when the layer
    improves in L\*) ends the trial at 6.2091 bits, no better than per-grandparent acceptance.
  - Whole-layer acceptance on the first sweep and per grandparent on re-sweeps ends trial 3 at 6.1836 bits, below
    both arms. At 6 seeds it beats #1389 at 4 (mean −0.21% in bits) and the old rule at all 6. But over the 59
    `-N10` configurations it gives back about half of #1389's gains: L\* powergrid +0.353%, netscience +0.266%, the
    family at 50k links +0.03% to +0.08% in bits. Whole-layer on the leaf layer only, or on the first sweep's leaf
    layer only, does not recover trial 3 (6.2109, 6.2084).
  - **Kept as it is (Daniel).** No rule tried keeps both the deep hierarchies' gains and web-NotreDame's best trial.

### F82 — The two-level aggregation ignored the preferred-modules bias, and the gated merges paid for it (2026-10-27)

F80's snapshot measured both engines in one session and turned word_assoc (pref.) `-2 -N10` around: columnar 17%
slower than OO in seconds, 13% in instructions, and 0.62% above it in bits. All numbers below are instructions
retired and best-of-trials bits at `--seed 123`. Another session's sweep held the load average at 50–95 throughout,
so no seconds are quoted.

- **Reproduced on a fresh build of tip `d225e812`** (md5 `4e84aca0…`, the snapshot's binary): columnar 11.73480892
  bits at 46.1G, OO 11.66306850 at 40.9G. Without the flag, columnar takes 35.4G and OO 42.2G. So the flag costs
  columnar **+30% in instructions** and OO −3%.
- **Profile (`sample`):** a third of the columnar trial is `coarsenModules` → `mergeLeafModulesWithinParents` (~19%)
  and `retuneLeavesWithinModules` (~12%). The unbiased run never enters them: its merge pass returns at once with no
  participating correction. `PreferredModulesCorrection` joined the leaf move loop (`participatesInMoveLoop`) but not
  the module passes (`participatesInModuleMoves` was false). So the aggregation optimized the base objective and
  stopped at the natural ~760 modules. The merge ↔ retune interleave of `optimizeTwoLevelStack` then merged them
  greedily, one bit per merge, down to 25. OO's `BiasedMapEquation` charges the bias in every aggregation pass. This
  is #834's pathology for the memory objective, on the one move-loop correction #834 did not cover.
- **Fix: the bias joins the module passes.** Its state is a member count per module, so K is counted the same
  whether the movers are leaves or units, and `setUnits` has nothing to rebuild.
- **Joining the module passes switches on everything that flag gated for Mem/Meta.** Each was measured with an
  env-var knob in a throwaway build. The configurations: 11 pref runs (word_assoc K = 25, 100 and 3000, jazz 10 and
  100, netscience 50, powergrid 30 and 1500, polblogs 5 and 400, air30k 20), each `-2` and standard, `-N5`
  (word_assoc K = 25 at `-N10`).
  - **The descending trajectory repair (#889) pays.** Without it, word_assoc K = 25 `-2` ends at 11.66589772 bits
    instead of 11.64024275 (+0.22% in bits), saving only 1.5% in instructions. Over the 22 runs it costs 0–4.3% in
    instructions for up to 0.55% in bits (powergrid K = 30). The regroup ladder reads the retained trajectory, so
    turning the trajectory off turns the ladder off too; measured together they looked like −11%.
  - **The regroup ladder never moves a bit:** bits are identical on all 22 runs, at a cost of 0–26% in instructions
    (word_assoc K = 25 `-2` +11.3%, powergrid K = 30 `-2` +25.7%). Its own comment says why it exists: an attribute
    codebook's reward is superadditive in module size. A module-count bias is not.
  - **The winner's deep repair and the leaf-level split never move a bit either:** bits identical on all 22 runs,
    up to +78% in instructions (word_assoc K = 3000 `-2`).
  - So a new correction trait, `tracksUnitAttributes()` (Mem/Meta), gates the ladder, the deep repair and the
    leaf-level split, and `hasModuleMoveCorrections` becomes `hasAttributeCorrections`. The trajectory repair stays
    on `participatesInModuleMoves`.
- **Result, the fix against the tip:**

  | run | tip bits | fix bits | tip instr | fix instr |
  |---|--:|--:|--:|--:|
  | word_assoc K = 25 `-C -2 -N10` | 11.73480892 | 11.64024275 (−0.806%) | 46.15G | 34.85G (−24.5%) |
  | word_assoc K = 25 `-C -N10` | 11.73480892 | 11.64534667 (−0.762%) | 49.86G | 43.38G (−13.0%) |

  F80's snapshot put the +0.62% in bits down to #1068, but on a two-level partition the leaf and top counts are the
  same number, so #1068 cannot move a `-2` row. The gap was the aggregation.
  Against OO, `-2` goes from +0.62% to **−0.196% in bits** and from +13% to **−14.7% in instructions** (OO 40.88G,
  same session). Standard goes to −0.152% in bits and −20.5% in instructions (OO 54.6G, carried from F80).
- **Over all 22 pref runs the fix is never worse in bits.** It is better on 13: powergrid K = 30 by 16.9% (`-2`) and
  18.5% (standard), air30k K = 20 by 2.7% (standard), word_assoc K = 100 by 0.34% (`-2`). Instructions fall on 16 runs.
  They rise on four, three with a gain in bits:
  - powergrid K = 1500 standard: +24.6% in instructions, at −3.4% in bits.
  - air30k K = 20 standard: +14.0%, at −2.7% in bits.
  - air30k K = 20 `-2`: +1.6%, at −0.55% in bits.
  - jazz K = 100 standard: +0.5%, at no bits change.
- **Every other objective is untouched.** Every trial of 12 runs without the flag is bit-identical to the tip, at
  ±0.4% in instructions: word_assoc `-d` and `-2d`, air30k plain, `-2`, `-d --regularized` and `--meta-data`,
  lazega meta, malaria, wikispeedia `-2d`, om5 E50000 `-d`, polblogs, powergrid.
- **Above-natural K_pref did not move.** That is K_pref at or above the unbiased module count: jazz K = 100,
  polblogs K = 400, word_assoc K = 3000. Every trial is bit-identical between the tip and the fix there; only the
  work changes. Why the aggregation cannot move them was not traced.
- **The standard search's hierarchical-first trials are untouched, and they lose.** These are the odd trials;
  `m_columnarFlatFirstTrial` makes the even ones flat-first. On word_assoc K = 25 the odd trials end at 11.90–11.95
  bits, and trial 3 returns three levels with 2 top modules. The even trials are the `-2` partitions. The odd trials
  never pass through the biased two-level aggregation, and their stack prices K at the leaf level (#1068). So they
  can settle on 25 leaf modules under two top ones, a partition OO would charge 23 bits. #1068 is decided, for the
  top-module count (Daniel, 2026-09-05, on the issue), but not implemented. Until it is, the leaf reading costs the
  standard search about half its trials on this row.

### F82 addendum — The deep repair does lower the bits for the bias; F82's sweep read the wrong codelength (2026-10-28)

F82's "the winner's deep repair and the leaf-level split never move a bit either" is wrong. Its knob sweep read the
best of `--timing-json`'s per-trial codelengths. Each is one trial's own result. The deep repair runs after the
trials, on the winner, and only the console's "Best codelength" includes it. The ladder runs inside the trials, so
its "never moves a bit" stood. Re-measured on the branch rebased onto `403ac199` (#1401), reading the final
codelength: F82's 22 runs plus word_assoc K = 25 `-N1` both ways. Each gated pass was switched back on alone, in
pairs with the repair, and all three together. Instructions are summed over the 12 runs of each search
(`columnar_wip/pref-mm-attribution.tsv`).

- **The ladder:** identical bits on all 24, at +2.8% (standard) and +7.9% (`-2`) in instructions. F82 stands.
- **The leaf-level split alone** is identical and free. In-trial splitting is off by default (`COL_HSPLIT`), so the
  leaf level is split only inside the winner's repair (`COL_HSPLIT_WINNER`), and the switch reaches nothing without
  it.
- **The deep repair alone:** 9 runs lower in bits. word_assoc K = 3000 `-2` −2.0%, polblogs K = 400 `-2` −1.6%,
  word_assoc K = 25 `-N1` −1.39%, powergrid K = 1500 `-2` −0.21%, word_assoc K = 100 −0.17% and −0.20%, word_assoc
  K = 25 −0.08% and −0.12%, powergrid K = 30 `-2` −0.05%. Cost: +8.5% (standard) and +24.0% (`-2`) in instructions,
  paid on every run.
- **With its leaf-level split**, 4 more standard runs drop: polblogs K = 400 −1.65%, word_assoc K = 3000 −1.69%, and
  two by under 0.02%. The standard search's cost becomes +33.6%.
- **All three:** one more run drops, word_assoc K = 25 `-2 -N1`, by 0.20% in bits at +150% in instructions.
- **The trajectory repair**, as F82 found, pays: without it 10 runs end higher in bits, by up to 0.55%.

So the trait's gate is right for the ladder and costs nothing for the leaf split alone, but it withholds the deep
repair's gains. The PR keeps the repair off for the bias. The tip never ran it there (its gate needed the module
passes), so the PR takes no trade. Turning the repair on costs 60–80 times as much in instructions as it gains in
bits (mean gain over the runs of a search), and that trade is Daniel's call. Why the repair finds what the
trials miss on these runs was not traced.

The F82 result reproduces on the rebased branch. word_assoc K = 25 `-C -2 -N10` is 11.64024275 bits on both bases,
and against `403ac199` it is −24.6% in instructions and −26.8% in seconds (minimum of 5).

Lesson: a pass that runs after the trials needs the final codelength. The per-trial values answer per-trial
questions only.

### F83

**The non-redundant code has two scores, and the engine computed the one that is not a codelength.**
`--non-redundant` reported `L*`, the sum of the non-redundant codebooks' *entropies*. The code is proper
but **unmatched** — a codebook's model weights are not the frequencies the walk puts through it — so its
entropy is not its price. What that code actually costs is the sum of the same codebooks'
*cross*-entropies against the flow they carry, `L̂*`. That is at once an exact codelength, an exact
negative log-likelihood with no partition-dependent normaliser, and a function of the flow model, which
`L*` is none of. So `--non-redundant` now reports `L̂*`, and `L*` is gone from the engine.

The closed form, derived and verified outside this repository (`output/primer/rungs_models.py`,
`output/theory_dcsbm/ce/ce_core.py` in the research project; residual 8.9e-16 against the explicit
hierarchical kernel), with `Z_a = p_a + q_a`, `E_v = sum_{c in ch(v)} q_c` and `D_v = q_v + E_v`:

```
L̂* = H(p)
   + sum_{leaf modules a} [ p_a lg Z_a + q_a lg(p_a / q_a) ]
   + sum_{internal v}     [ sum_{c in ch(v)} q_c lg((D_v - q_c)/q_c) + q_v lg(E_v / q_v) ]
```

The engine needs the enter/exit split (`q^en != q^ex` under recorded teleportation), which the derivation
above does not carry. Doing the same accounting with the two rates separate:

```
leaf a:     p_a lg Z_a - q^ex_a lg q^ex_a + q^en_a lg p_a            (Z_a = p_a + q^ex_a)
internal v: sum_c [ q^ex_c lg(D_v - q^en_c) - q^en_c lg q^en_c ] - q^ex_v lg q^ex_v + q^en_v lg E_v
            with E_v = sum_c q^en_c, D_v = q^ex_v + E_v
```

which reduces term for term to the single-rate form when `q^en == q^ex`. That is what
`scoreStackLhat` implements.

**Three properties that made the implementation small**, each pinned by a test:

1. **Only module-level statistics survive.** Every pairwise crossing rate cancels at every internal node,
   because all flow leaving a child either reaches a sibling or leaves the parent, and both are coded
   from the same leave-one-out index book. A node's term therefore reads only its own enter/exit rates
   and its children's — no `O(n)` term anywhere above the leaves.
2. **`H(p)` is the only term that touches leaf flow, and it is partition-independent**
   (`-sum_i plogp(p_i) = -sum_m F_m`). So `L̂*` consumes `F` at the uniform rate 1, exactly as the base
   map equation does, and `ColumnarStackView::leafCodebookRates()` returns empty for it. `MemCorrection`
   substitutes the physical-node `F` unweighted — the whole of #1009's hazard is absent here rather than
   re-solved. Checked on the exactly lumpable state duplication: invariant to 1e-12 on undirected,
   PageRank-directed and rawdir.
3. **A pass-through (single-child) level costs exactly 0**, as under `L*`: there `D_v - q^en_c == q^ex_v`
   and `E_v == q^en_v`, so the node's two terms cancel. `padLeafPathsToUniformDepth`'s padding is free
   under this score too, with no special case. Measured, not only argued: the 12-node network scored
   through two module levels and through three with a pass-through gives 2.909481872608 both ways.

**Validation.** Engine against the Python closed forms, read from `-o json`, worst residual **2.7e-15**
over: a 3-level 12-node network (2.485869478407), a ragged tree (2.697675675508), a pass-through tree,
weighted karate at K=3 (3.950758387291, the handoff's reference value), karate singletons and karate as
one module. On `ninetriangles -C --non-redundant -N10` the engine reports 3.077553137896 and the Python
closed form gives 3.077553137896 for the tree it wrote.

**The leaf move loop is unchanged and stays on the base map equation.** It was never `L*`-aware
either, so there is no analogue of the known negative result to transfer: base-`L` building blocks
with the non-redundant score driving the structural search is what both did. `--non-redundant-exact`
is inert and has been since it was added — checked, not assumed: `m_nrExact` is written by its setter
and read nowhere in `src/`, and `ninetriangles -C --non-redundant -N10 --seed 123` gives
3.077553137895930, 3 top modules, 3 levels with and without the flag. Whether an `L̂*`-aware move loop
would help is untested, and cheaper to try than it was for `L*` — property 1 above makes a single-node
move `O(depth + |ch|)` rather than `O(n)`.

**What the two objectives find differs, sometimes a lot.** `-C --non-redundant -N10 --seed 123`,
old binary against new, **with each network's own flags from `benchmark-networks.md`**: jazz 6 top
modules → 9; word_assoc `-d` 1789 → 2; malaria 2 → 25; wikispeedia `-d` 199 → 58. Not a regression
on either side — they are different objectives — but it is the size of the change the replacement
makes to every `--non-redundant` run. The flags matter: `word_assoc.txt` carries its directedness as
the comment `# directed` on line 2, which Infomap reads as a comment, so without `-d` the same two
runs give 2820 against 2841 and the example falls apart.

### F83 addendum

**Decision, same day: `L*` comes out entirely, rather than staying behind a score selector.** The
first cut of this change kept it, on the measurement argument: the 44-cluster landscape depth
comparison that favoured nested descriptions was measured under `L*`, and re-running it as a strict
A/B on one binary needs both. Daniel's call on reading the PR was the other way — keeping a second
score is unnecessary complexity, "and it's not correct anyway". So `--non-redundant-score` is gone
(option, config field, fingerprint key, bindings), and with it `scoreStackLstar`, `nrEnterWithin`,
`nrExitTerm`, `nrLeafCodebookRate`, `ColumnarStackView::leafCodebookRates()` and `MemCorrection`'s
rate-weighted branch.

The depth comparison is still wanted, but as an `L̂*`-only measurement — what hierarchical `L̂*` finds
on the 44 landscape clusters — not an A/B against an objective nobody intends to use again.

**What the removal simplifies, and what it quietly re-opens.** `leafCodebookRates()` existed because
a correction that SUBSTITUTES one quantity for another inside a base codebook term inherits that
term's coefficient, and `L*` charged `F_m` at a per-module rate >= 1 instead of at 1 (#1009). Both
surviving objectives charge it at exactly 1, so the whole mechanism goes and `MemCorrection`
telescopes unconditionally. The exactly-lumpable-state-duplication invariance stays as the guard.

The same rate was the stated reason `--lossy --non-redundant` is rejected (#1011, F38): the noise
credit hands the naming cost back at coefficient +1, `L*` charged it at more, and the multiplier
belonged inside the `max(0, .)` so it moved the gate. Under `L̂*` that obstacle does not exist. The
rejection stays all the same, for what was always the other half: the rate-distortion trade-off is
derived against the standard map equation's codebook structure, and `noiseTopModules()` /
`getLossyRate()` / `getLossyDistortion()` are base-flavoured. Lifting it is now a decision backed by
that work rather than a blocked one — a change of status worth recording, not a change made here.


### F83 addendum 2

**The leaf term weighted `lg Z_a` by the wrong rate, and no test could have caught it.** Found by an
adversarial review pass, confirmed here against an explicit kernel before any code moved.

`lhatLeafModule` charged `moduleFlow * lg Z_a`. The coefficient of `lg Z_a` is how often the within
book is **opened**, which is not the module's flow: the book names a node once per arrival from
*inside* the module and emits `exit` once per step leaving it. `moduleFlow` is the visit rate — the
**in-flow** — so arrivals from inside are `moduleFlow - q^en`, the other `q^en` being the enter
book's job. The weight is `(moduleFlow - q^en) + q^ex`.

Decided by construction, not by algebra on either candidate: build the kernel `T` entry by entry
from the model's definition, check its rows sum to 1, and take `-sum_ij pi_ij lg T_ij`.

| case | kernel NLL | `p_a` weight | `(p_a - q^en + q^ex)` weight |
|---|---|---|---|
| twotriangles as arcs, rawdir | 1.404184397997 | 1.323448905791 (8.1e-02) | 1.404184397997 (**2.2e-16**) |
| random 9-node digraph, 3 modules | 3.207706401334 | 3.223137497935 (1.5e-02) | 3.207706401334 (**0.0**) |
| undirected control | 1.999192930915 | 1.999192930915 | 1.999192930915 |

**Which flow models it moved, measured rather than reasoned** — a fixed two-module partition of
`twotriangles_flow.net`, the pre-fix build against the fixed one:

| flow model | before | after |
|---|---|---|
| undirected | 1.999192930915 | unchanged |
| `-d` (PageRank, unrecorded teleport) | 1.894664603626 | **1.791821407552** |
| `--flow-model rawdir` | 1.323448905791 | **1.404184397997** |
| `--flow-model outdirdir` / `undirdir` | 1.323448905791 | **1.404184397997** |
| `-d --recorded-teleportation` | 2.232277604428 | unchanged |

So this was **not** confined to `rawdir`, as the first scoping of it had it: ordinary `-d` is
affected too, and that is the common directed case.

The rule is sharper than "directed", and sharper than "stationary": `q^en` and `q^ex` agree exactly
when the enter/exit rates **account for every step the visit rate counts**. Undirected flow
satisfies that, and recorded teleportation restores it by folding the teleport flow into enter/exit.
Unrecorded teleportation does not — the teleport steps are in the PageRank node flow and absent from
the link flow — so `-d`, `outdirdir` and `undirdir` all come apart, and `rawdir` never balanced.
**Stationarity is not the condition**: the PageRank walk is perfectly stationary; what fails is the
recording. Measured on the research side, on a six-node digraph at `alpha = 0.15`, as
`max|q^ex - q^en|` over modules: recorded teleportation `1.11e-16`, unrecorded `1.78e-02`, rawdir
`2.22e-01` — the mechanism, where the engine before/after above is the consequence.

**The first scoping reached the source comments before it was measured.** `lhatLeafModule` and the
new rawdir test both carried "the two rates come apart only under rawdir", and the test comment went
further and claimed PageRank-directed runs *cannot* tell the rates apart — which the `-d` row above
flatly contradicts. Corrected in both. Worth the line because the number was right and the sentence
next to it was wrong, which is the harder failure to notice: nothing in the arithmetic disagreed.

**Why nothing caught it.** Every absolute golden in the PR was undirected, where the two weights
coincide identically. The one directed case asserted `isfinite`, `> 0` and `!=` the other two
objectives, and said so in its own comment. Swapping `qEnter` and `qExit` in `lhatLeafModule` left
every assertion passing. The gap was upstream too: `output/primer/rungs_models.py` carried one `q`
per tree node, so the reference had no directed branch to disagree with.

Now pinned three ways: four unit goldens on `lhatLeafModule` with `q^en != q^ex`, two of them
one-sided (`q^ex = 0`, then `q^en = 0`) where a swapped argument is unmistakable; an end-to-end
`--flow-model rawdir` golden of 1.404184397997 taken from the **explicit kernel**, so it would also
catch a closed form that failed to cancel a pairwise crossing rate — which no golden derived from
module-level statistics can; and the directed 6-cycle, whose uniform flow is known by symmetry.

**Lesson.** "The undirected and directed paths share the same code" is not coverage. Two quantities
that are equal under the default flow model need a fixture where they are not, or the code is free
to confuse them.

### F84 — Preferred modules count the top modules: the search has to build the top for the bias, the top it builds can be padded, and two stamps of "number of modules" were wrong (#1068) (2026-10-29)

#1068 settled that `--preferred-number-of-modules` counts the top modules, OO's `root.childDegree()`; the columnar
bias counted leaf modules. Moving the penalty alone is not enough. Priced at the top, the tip's `-C` trees
cost 103.1 bits on jazz K = 100, 402.0 on polblogs K = 400, 1499.9 on powergrid K = 1500 and 3005.7 on word_assoc
K = 3000: its search steers the leaf count, and its up-build then stacks 5 or 6 top modules on K_pref leaf modules.

**The design.** The bottom and the up-build run unbiased, and the bias enters where top modules are formed.
- **Leaf crossing.** The unbiased bottom has fewer modules than K_pref, so no level above it gets closer. The top
  is the leaf partition, searched with the bias from that bottom and from singletons; the better is kept.
- **Crossing regroup.** The up-build would drop below K_pref. The modules of the last level above it are
  regrouped with the bias, from singletons and from the last unbiased super partition. The regroup is pushed only if
  it beats that level's own index codebook plus its penalty.
- `refineTopLayer` prices its regroup with the bias. `mergeLeafModulesWithinParents` counts it only without a
  grandparent.

On 24 runs (12 networks × standard and `-2`, `columnar_wip/pref-top-vs-oo.tsv`), the standard search is lower in
bits than OO on 9 of the 10 comparable runs, by 0.22% to 1.89%, and never slower. word_assoc K = 3000 is 0.80%
higher, as its `-2` is. `-2` is bit-identical to the tip: on a two-level partition the leaf modules are the top.

**Padding.** Where no natural level lies near K_pref, the cheapest K_pref top modules are one holding nearly
everything plus small ones. Top modules (non-trivial, effective) against OO:

| run | this PR | OO |
|---|---|---|
| word_assoc K = 25 | 25 (8, 1.0) | 25 (25, 21.4) |
| word_assoc K = 100 | 100 (30, 1.0) | 100 (100, 79.0) |
| polblogs K = 5 | 5 (1, 1.0) | 5 (5, 2.6) |
| science2001 K = 25 | 25 (14, 2.9) | 25 (25, 14.9) |

It is the objective's optimum. On word_assoc K = 25 the padded tree costs 0.0055 bits more than the unbiased run,
and any thorough regroup of a fine level finds it. OO avoids it only by construction: it builds its top as a flat
partition first. Where a natural level does cross K_pref the regroup is balanced: powergrid K = 30 regroups 88
modules into 30 at 25.3 effective, OO 29.4. Avoiding padding would take a second construction for the
no-crossing case plus a gate on the top regroup. Daniel kept the design as it is, to keep the code small for a
rarely used option.

**Empty modules counted as modules.** A level split that relocates units across grandparents re-aggregated the
levels above while keeping each level's size, so a grandparent left without children stayed as an empty module.
It costs nothing in the map equation, but a level's size stopped being its module count. The new penalty read it
as one: air30k K = 20 `-C -N5`, where the winner's split repair emptied 7 of 20 top modules, reported 5.4280 bits
for a 13-module top that scores 12.4280. The first fix counted the non-empty top modules in the penalty. It was
replaced by dropping the module where it empties (`ColumnarStack::reaggregateFrom`, cascading upward):
- every reader of a level's size gets a module count, including the entropy bias's free-parameter count;
- the #1375 seed compaction, which existed for the same empty ids, goes, with an assert in its place.

On 14 memory, metadata, multilayer and entropy runs (`columnar_wip/pref-top-drop-ab.tsv`) the bits are identical
wherever modules drop without the bias (om6 E100k `-d`: 83, wikispeedia `-d`: 3). Seconds move −2.1% to +0.8%.

**The dissolve under the bias.** It was off, as OO's pass is. Dissolving a module below the top leaves the count
alone, so it now keeps only the top modules out of its candidates. It lowers air30k K = 20 by 0.93% (−1.06% at
`-N1`), powergrid K = 30 by 0.66%, and netscience by 0.005%. It leaves the other 18 standard searches bit-identical,
with time unchanged within noise (`columnar_wip/pref-top-dissolve-ab.tsv`).

The pass stamps the kept nodes from its own terms. Its root stamp held the base index term and the per-node
charges but not the penalty, which the bias charges to the root as one scalar. The reported codelength was
right, but the per-level table summed to the penalty less: netscience K = 50 reported 221.36 bits over a table of
3.36. Every check on air30k and powergrid passed, because there the top count equals K_pref and the penalty is 0.
The fix carries the penalty unchanged. The test that pins it uses two disjoint copies of ninetriangles with
K_pref = 1, where the component floor (#1407) holds the top at 2.

**Cost.** In the snapshot, word_assoc (pref.) K = 25 is the one changed configuration, in four searches:
- −1.75% to −5.19% in bits;
- +14.0% to +68.3% in seconds and +32.7% to +92.3% in instructions.

A profile puts the time in `refineLayerWithinGrandparent` (248 → 1264 samples on `-C -N10`). The answer now has a
level under 25 top modules, one of which holds nearly all of the network, so re-deriving a layer within its
grandparent is close to a whole-network re-solve. It is also where the bits come from: on `-N1` the built tree is
11.7245 bits and the refined one 11.4585. On the 24 runs, word_assoc K = 100 pays the same refine for −0.16% in bits
at +17.4% in seconds (+33.7% in instructions). That is the marginal case, put to Daniel with the snapshot.

Lessons:
- A count read off a container's size is a module count only while the container is compact. Fix the container,
  not the reader: the reader-side fix covered one reader, and two more read the same size.
- A penalty charged to the root as one number has to survive every path that re-derives per-node stamps. Checks
  where the penalty is 0 cannot see it, so test where it is not.

### F84 addendum — The scorer without a partition dropped the bias on state input, and the rebase onto #1415 (2026-11-05)

**The fallback took the penalty from an objective that does not carry it.** `objectOrientedTreeCodelength`
scores a tree the columnar stack cannot represent, including `-C --no-infomap` with no partition. F84's
first cut took the penalty from `calcTreeCodelengthCost(root.childDegree())`, since both engines now
count the top modules. But only the biased map equation implements that term; the memory, meta-data and
lossy objectives return 0, while the columnar stack composes the bias with all of them. On the Python
suite's four-state network, K_pref = 2 scored 1.5 bits, the same as without the flag, and
`test_columnar_scoring_without_a_partition_applies_the_module_preference` failed in CI. The fallback now
swaps the object-oriented term for `PreferredModulesCorrection::costOf` on the root's child degree, as it
did before F84 but at the top: 3.5 bits for 4 top modules. Ordinary input is unchanged (5.2516 bits on
the suite's five-node network, the same as OO).

**The rebase moved nothing outside `--non-redundant`.** `f498d820` brings #1415 and the netgamut
inputs. Both arms of the new sweep give the same codelength as the 2026-10-29 session on all 317
configurations outside `--non-redundant`, so the per-part attribution measured before the rebase still
describes these commits.

Lessons:
- "Both engines count the same thing" is a claim about the count, not about which objectives charge it.
  Check a shared term on every objective that composes with it, and on state input in particular, where
  OO's objective is a different class.

### F85 — Preferred modules below the number of connected components: OO merges them through its random moves, the columnar engine now through a candidate for units without links (#1407) (2026-11-05)

**What was wrong.** With `--preferred-number-of-modules K`, the columnar engine never ended with fewer
top modules than the network has connected components. netscience (netzschleuder's, 1461 linked nodes in
268 components, the largest 379 nodes and 102 of them pairs) at K = 50 gave 268 top modules and paid
218 bits of penalty: 222.80 bits under `-2`, 221.37 in the standard search. The move loop offers a unit
only its neighbours' modules (and an empty one), and the gated merges only linked pairs, so two
components never shared a module.

**How OO does it.** OO tries 5 random target modules for every node of degree at most 2, in every move
loop of every run (`--num-random-moves 5`, `--max-degree-for-random-moves 2`, on by default). After
aggregation a whole component is a node without links, so random targets are its only candidates, and
the bias makes any merge pay while K > K_pref. Checked: OO with `--num-random-moves 0` gives
222.7996693 bits and 268 modules, exactly the columnar result.

**The fix.** A unit without links at its level is offered the module of the previous such unit in the
shuffled sweep, while a correction reports that unlinked merges pay
(`ColumnarCorrection::rewardsUnlinkedMerges`; the preferred-modules bias while K > K_pref). It is OO's
random partner without a random draw or a search, restricted to the units that have no other way out,
and a merged pair resets it, so components merge in pairs rather than into one module. OO's general
random moves were measured before (#1357's sweep) as a coin flip with collapses up to +4.9% in bits;
this candidate fires only under the bias and only on units without links, so every other run is
untouched.

**Results** on the 24 preferred-modules runs, against #1408, seconds the minimum of 3 interleaved:
- netscience K = 50: `-2` 222.80 → 5.137 bits (OO 4.799), standard 221.37 → 3.365 bits (OO 3.404),
  both at 50 top modules, at +0.001 s and +0.003 s.
- science2001 K = 25 `-2`: −0.19% in bits (to +0.03% above OO); air30k K = 20: `-2` −0.87%, standard
  +0.076% in bits. Both have small components besides the giant one (air30k's state network 6, science2001
  one plus 2 nodes without links), so the candidate fires there too.
- The other 19 runs give the same codelength.

**Why the standard search lands below OO and `-2` above it.** The standard search's 3.36465 bits is the
unbiased `-C` codelength of netscience (3.364651): grouping whole components under one top module costs
nothing in a hierarchy, because no flow enters their submodules, so the bias is satisfied for free. `-2`
has no such level, and every merge of two components costs (p_a + p_b)·h(p_a / (p_a + p_b)) bits for
modules without exit flow. There the two engines spend the merges differently: OO keeps the 379-node
component in 15 modules and groups the small components into about 35 modules of up to 20 components;
the columnar engine squeezes it into 5 modules and spreads the small components over 45 modules of up to
8. Merges inside the large component cost more bits than merges between small components, and the
columnar move loop takes them at full speed in every sweep, while the pairing can only halve the units
without links once per aggregation pass.

**The candidate's own cost, and where it lives.** The first cut put the candidate in the move loop every
run uses. It changed no codelength in the 332-configuration snapshot, but instructions rose +0.24% summed
(median +0.21%) on runs that never offer it. Deciding once per sweep whether to look at a unit did not
help (+0.24% to +0.53% on five runs), so the extra state in the hot loop was the cost, not the check.
`moveLoopWith` now takes a `LinklessPartners` template flag, set when a correction in the loop steers the
number of modules (`targetTopModules`), and the loop every other run uses is the one it used before:
−0.18% to +0.05% in instructions on the same five runs, +0.019% summed over the snapshot.

**A side effect: the index codelength rounds below zero** when no flow crosses the top modules, on both
engines (−1.5e−15 on six disjoint triangles, #1416). The test for this fix pins the codelengths instead of
calling `checkRunSanity`.

Lessons:
- When an OO parity gap has a mechanism, switch the mechanism off in OO before designing the columnar
  side: `--num-random-moves 0` reproduced the columnar number to the last digit in one run.
- A rarely used option's code belongs in a loop of its own when it sits in the hot path: measured in
  instructions, the state it adds costs every run, even where the branch never fires.
- A count-based term (1 bit per module) prices every merge the same, so which merges happen is decided by
  the order the search offers them, not by their base cost. The gap to OO under `-2` is that order.

### F86 — Preferred modules on many components: the large component was squeezed in the aggregation passes, because units without links only paired; OO's five targets, taken from the sweep order, close most of the gap (#1407) (2026-11-11)

**The gap.** After F85, netscience (268 components, the largest 379 nodes) at K = 50 under `-C -2 -N5 --seed 123`
gave 5.137312 bits against OO's 4.79945 (+7.04%), both at 50 top modules. The columnar engine kept the
379-node component in 5 modules and spread the small components over 45 modules of up to 8; OO keeps it in 15
and groups the small ones in 35 modules of up to 20.

**Where the squeeze happens.** Traced per pass with temporary prints (not committed), trial 4, the winner:

| pass | K | modules of the large component | modules of small components | most components in one |
|---|--:|--:|--:|--:|
| 1 (leaves) | 384 | 74 | 310 | 1 |
| 2 | 172 | 22 | 150 | 2 |
| 3 | 84 | 9 | 75 | 4 |
| 4 | 50 | 5 | 45 | 8 |

Not the leaf pass: OO with `--core-level-limit 1` (its level 1 plus one tune) ends at the same place, 381
modules, 71 for the large component and 310 holding one component each. The aggregation passes are where the
two differ. Every merge is worth the same bit while K > K_pref. The linked units of the large component chain
into their neighbours' modules in every sweep (74 → 22 in pass 2). F85's candidate offered a unit without links
only the module of the previous lone unit, so those units paired and stopped: a paired unit is not alone, and
no neighbour's move marks a unit without links dirty again. They halved once per pass (310 → 150 → 75 → 45),
and the linked units took the rest of the budget. OO with `--core-level-limit 2` has the small side at 96 modules
of up to 7 components and the large component at 26 (5 of them also holding small components); its raw
trajectory (`-vvv`) is 474 → 150 → 57 → 50 modules against the columnar 381 → 172 → 84 → 50.

**How OO does it.** Its random target is the module of a random unit, linked or not, the best of 5 by
codelength, in every sweep (`InfomapOptimizer`'s random moves for units of degree at most 2). A unit without
links can join a pair or a group, not only another lone unit, and a unit in a group re-sorts into a cheaper
one, which leaves its old partner alone to merge in turn.

**The fix.** A unit without links is offered the modules of the next 5 units in the shuffled sweep, whether
those hold one unit or many, and it stays in the sweep: each sweep shuffles anew, so each visit shows it 5 new
modules. No random draw and no state across units; still only in the move loop a count-steering correction
compiles in (`LinklessPartners`). It is offered them in every such loop, not only while K > K_pref: at K = K_pref
a unit can still re-balance two groups, which only the base codelength prices. Six disjoint triangles at K = 2
need that: with candidates only while K > K_pref, three pairs aggregate into 4 + 2 triangles (3.2516 bits) at
every seed, and only the descending repair's re-sort at K = 2 reaches 3 + 3 (3.1699, OO's and the pinned test's).
`rewardsUnlinkedMerges` is gone with it.

The variants, netscience `-2` K = 50, the mean of seeds 1–5 at `-N5` (each seed's best of 5 trials):

| variant (candidates while K > K_pref unless noted) | bits |
|---|--:|
| F85 (previous lone unit, each unit visited once) | 5.116 |
| previous lone unit, units without links kept in the sweep | 5.110 |
| next 5 units' modules, visited once | 5.048 |
| next 5 units' modules, offered to grouped units too, visited once | 4.967 (seed 123: 4.971) |
| next 5 units' modules, kept in the sweep | 4.882 |
| the same plus F85's previous lone unit | 4.898 |
| 5 random units' modules (a separate generator), kept in the sweep | 4.887 |
| next 1 / 2 / 3 / 10 units, kept, plus the previous lone unit | 4.908 / 4.882 / 4.894 / 4.895 |
| **next 5 units' modules, kept, in every loop the bias steers (this fix)** | **4.830** |
| the same, kept in the sweep only while K > K_pref | 4.830 |
| OO | 4.804 |

A cap on F85's pairs (a group of lone units grows to 3, 4 or 8 before a new one starts) is not a fix: 4.943,
5.049 and 5.280 bits at seed 123, and 6.497 without a cap. 2, 3 or 5 candidates cost about the same (netscience
`-2` at seed 123: 222M, 219M and 228M instructions) and differ in bits by trajectory noise, so the count is
OO's default, not tuned. At seed 123 the fix keeps the large component in 11 modules (2 also holding small
components) and the small components in 39 modules of up to 18.

**Results** on the 24 preferred-modules runs against F85's binary (seconds and instructions the minimum of 3
interleaved; #1420's snapshot has the table):
- netscience K = 50 `-2`: 5.137312 → 4.841108 bits (−5.77%; +0.87% above OO, from +7.04%), 0.0115 → 0.0145 s.
- air30k K = 20 `-2` −0.36% and standard −0.08% in bits, at +3.2% and +1.1% in instructions; science2001 K = 25
  `-2` −0.07% at −0.3%; polblogs K = 5 `-2` −0.16% at +0.1%.
- netscience K = 50 standard: the same 3.364651 bits at +13.7% in instructions (0.0339 → 0.0373 s). The standard
  search groups whole components under a top module for free (F85), so the candidates' extra visits buy
  nothing there; they are the cost. Counted on the intermediate version (candidates only while K > K_pref):
  keeping the units in the sweep took that run from 18.6k to 30.5k visits of units without links.
- polblogs K = 5 standard: +0.008% in bits at +3.7% in instructions, a different search path, not the
  candidate's work: the whole run visits units without links 38 times.
- The other 17 runs: the same codelength, instructions within −0.5% to +0.1%.
- The 332 configurations of the snapshot: no codelength changes (its only biased row, word_assoc K = 25, is the
  same); instructions +0.001% summed, median −0.005%; the 17 outliers in seconds re-time to −1.3% to +1.7%.

**What is left.** OO's own aggregation ends at 4.904 bits at `-N1 --seed 123`, and its coarse-tune takes it to
4.814. The columnar `-2` search has no step that splits a module and re-sorts the pieces against the bias; the
remaining +0.87% is in that step's range, not in the candidate's.

Lessons:
- A candidate that only pairs lone units is a matching: it halves them once per pass, whatever the search
  around it does. Under a count-based term, the rate at which one kind of merge can happen decides how the
  budget is spent.
- Trace the split per pass before designing the fix: the gap was in passes 2–3, not the leaf pass, and OO's
  `--core-level-limit` gives its per-level split to compare against.
- A candidate gated on the bias still rewarding a merge misses the moves that only the base codelength prices
  at K = K_pref: the pinned six-triangles test caught it, not the 24 runs.

### F87 — A large, dense memory network where the columnar search was slower than OO and worse: one lookup off its fast path, a comparison in the regroup ladder that was not like for like, a candidate no link offers, and a move only a group can make (#1460) (2026-12-11)

**The network.** The journal network of #1460 (`y2024_w5_n1000.net`, built outside the repository): 1,000
physical nodes (journals), 558,016 state nodes, 35.5M links, 63.6 links per state node. No memory network of
the benchmark set is large or dense: the largest by state nodes × physical nodes is om8 E50k at 1.3e7 with
1.0 link per state node; the journal network is 5.6e8.

**The gap on the tip** (`e423edb0`, md5 `2d03dc51`, the binary of the previous snapshot), flags
`-d --two-level -N 10 --seed 123`, the four arms side by side:

| arm | best (bits) | median (bits) | time per trial (s) | top modules | single-state modules |
|---|--:|--:|--:|--:|--:|
| OO, standard | 7.223618800 | 7.267907 | 91.7 | 846 | 444 |
| columnar, standard | 7.233624704 | 7.283779 | 95.9 | 937 | 696 |
| OO, `--regularized` | 6.870849300 | 6.874307 | 66.8 | 118 | 0 |
| columnar, `--regularized` | 6.894369987 | 6.896904 | 98.1 | 2570 | 2395 |

Columnar against OO: standard +0.14% bits at +4.6% time per trial; `--regularized` +0.34% bits at +47% time.
On every other benchmark row the columnar search is about as fast as OO or faster, so this network was not a
slower version of a known row. It was four separate things.

**M0, the time: `MemCorrection::physFlow` off its fast path.** The memory term asks, for every candidate
module of every state visit, how much flow of the state's physical node the module holds. A dense array
answers that when modules × physical nodes ≤ 8e6. A leaf loop has as many module slots as state nodes, so the
journal network (5.6e8) used the fallback: one `unordered_map` per module, 558,016 hash maps. A call-stack
sample of the `--regularized` search has `physFlow` on top in 8,858 of 17,405 samples (51%). One trial
executes 546.7G instructions in columnar against 571.7G in OO and takes 72% longer: the time is cache misses,
not work. The 200-journal network fits the dense array and columnar is faster than OO there (1.24 s per trial
against 1.42); the 400-journal network does not and it is slower (9.41 against 8.71).
The fix keeps the dense array where it fits and replaces the fallback by one open-addressing table (module →
flow) per physical node, all in one arena: a state visit asks for one physical node in every candidate
module, so its probes stay in that node's table. One trial, tip against fix, side by side: standard 98.5 →
61.1 s (−38%), `--regularized` 102.4 → 58.4 s (−43%), bits identical. On the suite all 332 codelengths are
identical and the instructions summed over it fall 1.47%. Using the table in every leaf loop, also where the
dense array fits, was −1.14% in the same session: not better, so the table stays the fallback. (The committed
build's own sweep, tip against the lookup commit, `70fb1b05`: 332 codelengths identical, instructions −1.59% summed, 5th
percentile −4.4%.)

**M1, the worst trials: the regroup ladder compared a candidate that had been given a leaf sweep with a best
partition that had not.** The words: during a trial the search holds the best partition it has found so far
(`bestTop` in `optimizeTwoLevel`; the code comments called it "the incumbent" until this PR). The regroup
ladder groups the trial's modules, or the blocks they were built from, in another way at one scale after
another (the rungs), and each grouping is a candidate that replaces the best partition so far only with a
lower codelength. A leaf sweep is one pass in which every leaf (here every state node) may move to a
neighbouring module. A candidate is built by moving whole blocks, so the ladder tests it "at leaf
granularity": the candidate gets one leaf sweep and is scored after it.
That score was compared with the best partition so far as it stood, without a sweep. The best partition's
leaves last moved before the aggregation passes merged its modules, so a sweep lowers its codelength as much
as it lowers the candidate's. On this network one sweep takes the best partition from 7.42 to 7.28 bits and
the candidate from 7.50 to 7.34; compared with the 7.42 without the sweep, the worse partition won in 8 of
10 trials (trace, seed 131: candidate 7.4058 accepted over 7.42, trial ends at 7.3475, the worst of the
ten). The comparison is now like for like: the best partition so far gets the same sweep, once for as long
as it stays the best, and only when the candidate first beats its codelength without the sweep. The detector
(the small first ladder that decides whether a trial runs the full one) reads its gain against the same
swept codelength. This is the change called the like-for-like comparison below.

**M2, the refinement gap and the single-state modules: the main module of a state node's physical node is
not a link neighbour.** A leaf loop offers a state node the modules of its link neighbours. Started from the
columnar search's best partition, OO's fine-tune moves ~121k state nodes (0.31% in bits), and 98% of them go
to the module that holds most of their physical node's flow. All 2,395 single-state modules under
`--regularized` are state nodes for which that module is not a link neighbour. `MemCorrection` now proposes
it (`proposeMoveTargets`), and this replaces the co-physical candidates behind `COL_COMERGE`, which offered
every module holding the physical node (~160 candidates per visit) and made the standard arm worse through
M1.

**M2, second part: where the candidate may be offered. It takes away what the module merge works with, so it
is the last step of the winner's repair.** Three forms were built; the first two were defects that the
suite's single seed and best-of-ten numbers did not show as such.

*Form 1, every leaf loop that starts from a partition.* The suite showed a small gain at a cost (overlapping
family −0.043% bits, +4.56% instructions). The cost was not the candidate's evaluations: on om4_N256_E100k
`-d -N10` an exact bound that skips 92% of them saved 0.9% of the instructions, while the run did 2,121 move
loops against 818. The per-trial codelengths show what happened (flat-first trials, bits, top modules in
brackets):

| build | trial 2 | trial 4 | trial 6 | trial 8 | trial 10 | best after repair | s |
|---|--:|--:|--:|--:|--:|--:|--:|
| tip | 6.8762 (108) | 6.8670 (105) | 6.8717 (98) | 6.8682 (117) | 6.8732 (97) | 6.860085 | 6.65 |
| form 1 | 6.9605 (15) | 6.9549 (16) | 6.8692 (99) | 6.8647 (117) | 6.8706 (101) | 6.859652 | 7.41 |

Two of five trials ended 1.2% longer than on the tip and the best of ten hid it (`-N2`: 6.9269 against 6.8597
bits, +0.98%). Stage trace of trial 2: the flat pipeline re-tunes the leaves before the module merge, and
with the candidate in that re-tune the merge takes the 360 modules to 139 (7.05 bits) instead of to 86
(6.98). A state node moved alone to its physical node's main module leaves two modules that no longer share
the node, so the merge that would have joined them no longer pays.

*Form 2, the trial's re-tune after its merge, and the repair's re-tune when its last split changed nothing.*
All five trials of that row are then below the tip's. But the suite's seed of om4_N256_E100k `-2d -N1` went
from 6.858825 to 6.935996 bits (+1.125%, 259 top modules against 179). Stage trace: the winner's repair
splits the modules and merges the pieces, and that is what takes this trial from 6.95 to 6.86 on the tip
(the merge after the first split takes 241 modules to 148, 6.9388 → 6.8730 bits). After the trial's re-tune
with the candidate the same merge takes 247 modules to 242. The trial had already spent what the repair's
merge needed. Single trials over 50 seeds (101–150, which include 123):

| form | mean (bits) | worst (bits) | better than tip | worse than tip | more than 0.1% worse |
|---|--:|--:|--:|--:|--:|
| tip | 6.85873 | 6.86253 | | | |
| form 2 | 6.85835 | 6.93592 | 49 | 1 | 1 |
| repair only, when the last split changed nothing | 6.85697 | 6.86195 | 44 | 3 | 0 |
| form 3 | 6.85668 | 6.86040 | 50 | 0 | 0 |

*Form 3, the last step of the winner's repair.* The repair runs split, re-tune and merge as before; when a
round improves nothing the next re-tune also offers the corrections' targets, and whatever they move gets
the three another round. Up to the first such round the repair is the repair without the candidate, so it
never ends worse, and the trials are not touched. On om2_N256_E50k `-2d --regularized -N1` over 30 seeds form
3 is better than the tip on 30 (mean −0.27% bits) and form 2 on 25 (−0.23%). On the 200-journal network it
gives the same result as form 2 (5.352291 bits standard, 4.818816 `--regularized`; without the candidate
5.356038 and 4.823916), on wikispeedia it keeps 91–99% of form 1's gain. The rule has one home:
`deepRepairTwoLevelStack` asks `retuneLeavesWithinModules(L, proposeTargets)`, which asks `moveLeaves`; no
other leaf loop offers the targets, and `MemCorrection` builds its per-node main module at the first request
of a loop.
Rejected on the way: offering it only to state nodes without link flow into their own module, or only to
single-state modules (removes form 1's cost and the journal gain: almost every accepted move on the journal
network is by a state node that has link flow into its own module); only in leaf loops over the whole
network (keeps form 1's defect); "repair only, when the last split changed nothing" as first coded never
offered it on the standard 200-journal run, because the loop stopped in the round that would have enabled it.

**M3, the two groups of trials (7.28 against 7.23): a move only a group can make.** 100–200 state nodes of
one journal (Nature Communications, Science, Nature Materials) sit in the wrong field module. Moving one
costs a new codeword for the journal in the target module; only the group pays. No single move finds it in
either engine, so a trial ends where its first sweep put the group. `moveAttributeGroups` forms, per module,
the leaves that share an attribute and have most of their link flow in the same other module, and lets the
piece recombination of the subdivision operator (`recombinePieces`) move them: once per trial before the
merge, and as the first piece source of the winner's repair. Winner-only reaches nearly the same best on the
200-journal network (5.351354 against 5.351353 bits standard, 4.819303 against 4.819084 `--regularized`) but
on the full network 7.1893 against 7.1784, so it runs per trial.

**M4, the repair's time: rounds that gain nothing.** With the candidate as its last step the winner's repair
took 133.6 s of an 899 s standard run and 107.6 s of an 881 s `--regularized` run on the full network. Stage
trace on the 400-journal network: after the re-tune with the candidate the repair ran 17 more rounds of
re-tune, merge and split, each gaining 1e-7 to 4e-6 of the codelength, until one changed nothing. The rounds
before the candidate behave the same on the tip, so this is the repair's own stopping rule: it ran until a
round changed nothing at all. A round that gains less than `kRepairStallGain` = 1e-5 of the codelength is now a
stall, and ends the repair where no correction proposes targets. Bits and instructions of one run, by
threshold:

| run | no threshold | 1e-5 | 1e-4 |
|---|--:|--:|--:|
| 400 journals `--regularized -N1` | 5.756629081 / 178.69G | 5.756644563 / 122.16G | 5.756664313 / 107.55G |
| 400 journals `-N1` | 6.180112471 / 142.92G | 6.180119084 / 111.59G | 6.180119084 / 110.61G |
| om4_N256_E100k `-2d -N1` | 6.857446224 / 12.872G | same / 12.619G | same / 12.121G |
| om2_N256_E50k `-2d --regularized -N1` | 7.535058798 / 15.764G | same / 15.620G | 7.528445363 / 22.388G |
| om8_N256_E100k `-2d -N1` | 6.875044995 / 20.951G | 6.873768731 / 20.263G | 6.876364617 / 13.267G |
| wikispeedia `-2d --regularized -N1` | 3.13750193 / 2.000G | same / 1.855G | same / 1.762G |
| air30k (meta) `-2 -N1` | 7.431718693 / 18.551G | same / 15.456G | same / 15.467G |

On these seven runs, of a build that has the candidate, 1e-5 costs +0.0003% in bits on the 400-journal network
for −32% in instructions and moves one other row (om8_N256_E100k, −0.02% in bits); at 1e-4 two family rows end
in another partition (−0.09% and +0.02% in bits), so the threshold stays where it mostly cuts rounds.
The commit by itself on the suite (the lookup commit against the stall commit, 332 rows): 313 codelengths the
same, 19 worse, none better; the largest om8_N256_E100k `-d -N10` at +0.066% in bits for −8.7% to −10.3% in
instructions (three tables), then om5_N256_E100k planted +0.056% for −55% and om8_N256_E100k `-2d -N1` +0.030%
for −31%. Instructions −0.76% summed (5th percentile −3.5%). The rounds it cuts did gain that much; with the
later commits the same rows end within 0.01% of the tip or below it.

**The repair loop with the candidate: three forms, one of which a test rejected.** A stall has to mean two
things: the end of the repair where nothing proposes targets, and the moment to offer them where a correction
does.

*Loop 1* ran rounds until one stalled, then one more whose re-tune offered the targets. On a network where
the targets move little this is a second full round (re-tune, merge, split) on a partition the first had
just confirmed: +5% to +15% in instructions on the family's `-N1` rows for less than 0.01% in bits, +27.6% on
om8_N256_E100k `-2d -c` planted.

*Loop 2* let the engine's own winner start stalled when the first split changed nothing, "since its trial
ended on a re-tune and a merge that changed nothing". Bits were identical to loop 1 on every row checked
whose winner is the engine's own, the seed checks held, and it cut most of the extra instructions.
`test_partition.cpp` "Columnar module merge prices recorded teleportation" failed in all three test
configurations: ninetriangles with metadata, 5.293338141 bits against OO's 5.265907296 (the tip and loop 1
reach OO's). That run is not `--two-level`. The winner of a hierarchical search that has two levels takes the
two-level repair (`deepRepairColumnarBest`), it is not at the fixed point of the two-level tail, and with
metadata no correction proposes targets, so a stalled start was no round at all. The assumption was true of
`--two-level` winners only (the same network with `--two-level` gives 5.289873248 on every build), and every
row checked before the tests ran was `--two-level`.

*Loop 3, the one kept.* Where no correction proposes targets the repair is the stall rule and nothing else.
Where one does, a first split that stalls is followed by a merge and the two count as a round: a winner
neither changes gets the targets in the first re-tune, not in a second one after a round that repeats the
trial's last. A re-tune with targets that gains less than a stall ends the repair before the merge and the
split. `deepRepairTwoLevelStack` asks the search whether a correction of the leaf loop proposes targets
(`correctionsProposeTargets`), which is the same predicate the leaf loop uses to build the extra candidates.
Instructions against the tip, one run each (bits against the tip are the same for the three loops on every
row but the two planted ones):

| row | loop 1 | loop 2 | loop 3 | bits against the tip |
|---|--:|--:|--:|--:|
| om6_N256_E50k `-2d -N1` | +15.2% | +8.6% | +10.5% | −0.0004% |
| om7_N256_E50k `-2d -N1` | +6.9% | −0.8% | +1.3% | 0 |
| om2_N256_E100k `-2d -N1` | +7.6% | +7.2% | +5.9% | −0.0072% |
| om8_N256_E50k `-2d --regularized -N1` | +9.3% | +7.2% | +7.4% | −0.0075% |
| om7_N256_E100k `-2d --regularized -N1` | +8.3% | +6.8% | +7.0% | +0.0020% |
| om8_N256_E100k `-2d -c` planted | +27.5% | +20.1% | +20.3% | +0.0019% / +0.0033% / +0.0033% |
| om6_N256_E100k `-2d -c` planted | +4.2% | −22.4% | −22.2% | +0.0169% / +0.0232% / +0.0232% |
| wikispeedia `-2d --regularized -N1` | +42.8% | +37.2% | +37.8% | −0.5081% |
| wikispeedia `-2d -N1` | +58.5% | +39.3% | +40.3% | −0.3031% |
| 400 journals `--regularized -N1` | +35.5% | +34.4% | +34.4% | −0.7201% |
| 400 journals `-N1` | +13.2% | +12.0% | +12.1% | −0.7237% |

**Where the single trials paid, and a first explanation that was wrong for most of them.** With loop 3, 29
single trials of the family paid more than 1% in instructions for less than 0.1% in bits (median +6.2% for
0.017%).

*The second tree build.* On om6_N256_E50k `-2d -N1` the repair's stages take what the tip's take (split 1 ms,
merge 15 ms, the re-tune with the candidate 31 ms, which moves one state node), and the row still paid +10.5%.
A run whose repair changes the winner at all builds the tree again with `initTree` and writes the result
again. A throwaway build that runs the repair and discards its result: 3.797G instructions against 4.148G
when it is adopted, without output files (+9.2%), 4.495G against 5.519G with them (+23%). Every trial builds
the tree as well, for 6% to 14% of its time (om6_N256_E50k 145 ms of 1.07 s, om8_N256_E100k 103 ms of 1.48 s,
400 journals 0.71 s of 11.5 s, all under load), so a run with ten trials and a repair builds eleven trees and
needs one.

*It is the cause on 3 of the 29 rows.* I took it for the cause of all of them. The console prints a
`Deep repair` line exactly when a repair's result is adopted, so one run per row and binary tells where the
second build is new: of the 152 single-trial rows the tip and loop 3 both adopt on 55, neither on 90, and
loop 3 alone on 7 (om6_N256_E50k `-2d -N1`, om2_N256_E100k `-2d -N1` and, twice, `-d -N1`, and three planted
rows). The other 26 costly rows adopt on the tip already: under `--regularized` the tip's repair gains 0.2% to
0.7% on a single trial.

*On those 26 the repair was confirming itself.* Stage trace of om4, om6 and om7 at E = 50k,
`-2d --regularized -N1`: after the stalled round the re-tune with the targets gains 0.0012 to 0.0019 bits
(0.015% to 0.024%) in 11 to 12 ms. Then come a merge and a split that change nothing (12 to 14 ms), a plain
re-tune that gains 3e-9 bits or nothing (10 to 12 ms), a second merge and split (12 to 14 ms), and a second
re-tune with the targets that gains nothing and ends the repair (10 to 11 ms). 48 of the 60 ms the step added
confirm what its first re-tune left.

*Loop 4: the merge and the split after a re-tune with the targets decide.* When they gain less than a stall
the repair ends: the leaves are where a leaf loop with the targets left them, and a plain re-tune directly
after it has nothing to find. When they gain a stall or more the rounds go on as in loop 3. Loop 3 against
loop 4, one run each:

| row | loop 3 (G instr) | loop 4 (G instr) | Δ instr | Δ bits |
|---|--:|--:|--:|--:|
| om7_N256_E100k `-2d --regularized -N1` | 9.826 | 9.473 | −3.6% | 0 |
| om8_N256_E50k `-2d --regularized -N1` | 5.687 | 5.388 | −5.3% | 0 |
| om2_N256_E100k `-2d -N1` | 6.773 | 6.584 | −2.8% | 0 |
| om6_N256_E50k `-2d -N1` | 4.136 | 4.129 | −0.2% | 0 |
| om8_N256_E100k `-2d -c` planted | 14.449 | 14.408 | −0.3% | 0 |
| wikispeedia `-2d --regularized -N1` | 1.792 | 1.627 | −9.2% | +0.0029% |
| wikispeedia `-2d -N1` | 1.380 | 1.198 | −13.2% | +0.0019% |
| 400 journals `--regularized -N1` | 120.955 | 109.824 | −9.2% | +0.0022% |
| 400 journals `-N1` | 110.111 | 105.159 | −4.5% | +0.0013% |

All 152 single-trial rows of the suite, loop 3 against loop 4: 128 codelengths the same, 24 worse by at most
0.0046%, none better; instructions −1.38% summed (5th percentile −5.2%), −3.1% to −5.5% on the family's
`--regularized -N1` rows at the same bits.

On the 400-journal network under `--regularized` the rounds this cuts were not empty: they gained 1.3e-4 bits
(2.2e-5 of the codelength) in 1.9 s of a 4.7 s repair, and the second re-tune with the targets alone gained
1.5e-5 of the codelength, more than a stall. The rule gives that up, +0.002% in bits for −9% in instructions
on a single trial.

*What is left on the single trials* is the re-tune with the targets, one merge and one split, and on the 7
rows above the second tree (om6_N256_E50k `-2d -N1` on the final build, minimum of 5 interleaved: 0.443 →
0.544 s, +23%, at +10.6% in instructions, for 0.0004% in bits). Building the winner's tree once, after the post-processing, removes that for
every row whose repair gains anything; it changes how a run is put together (the trial loop reads its
statistics from the tree) and is not in this PR.

**The result on the journal network.** Final build `7d468524` (md5 `d18e5782`; measured as built from `9d04a75e`, the branch tip before its
comments and commit messages were reworded, three local variables renamed and one enum given a one-byte base
type; a clean build of `7d468524` gives the same md5), flags as above, each flow
model's two engines side by side with nothing else running, `--timing-json`'s `timing.total_s`:

| arm | best (bits) | median trial (bits) | time per trial (s) | total (s) | winner's repair (s) | top modules | single-state modules |
|---|--:|--:|--:|--:|--:|--:|--:|
| OO, standard | 7.223618800 | 7.267907 | 84.2 | 864.0 | – | 846 | 444 |
| columnar, standard | 7.178440897 | 7.209173 | 61.1 | 673.6 | 38.1 | 1052 | 834 |
| OO, `--regularized` | 6.870849300 | 6.874307 | 60.1 | 624.5 | – | 118 | 0 |
| columnar, `--regularized` | 6.842988294 | 6.878481 | 60.3 | 641.2 | 15.6 | 113 | 0 |

Columnar against OO: standard −0.63% in bits at −22.0% in total seconds (−27.4% per trial); `--regularized`
−0.41% in bits at +2.7% in total seconds (+0.3% per trial: 606.8 s of trials against 606.1 s; the difference
is the winner's repair, 2.4% of the run, which takes the best trial from 6.877283 to 6.842988 bits, −0.50%).
On the tip it was +0.14% in bits at +4.6% in seconds per trial, and +0.34% at +47%. Under `--regularized` a
columnar trial still ends 0.06% above an OO trial (median 6.878481 against 6.874307 bits) with about 2,400
single-state modules; only the winner's repair empties them. The 834 single-state modules of the standard
flow model are state nodes with no flow or next to none (803 with none, 28 below 1e-9, the largest 1.3e-9),
which no term of the codelength places; OO leaves 444 such alone (419 with none).

**Each change's share on the journal network.** The final build against a build without one change, same
flags, three runs at a time, so only the repair's seconds are comparable with the table above and only
roughly:

| build | standard: best (bits) | vs final | median / worst trial | repair (s) | `--regularized`: best (bits) | vs final | repair (s) | single-state modules (std / reg.) |
|---|--:|--:|--:|--:|--:|--:|--:|--:|
| final | 7.178440897 | | 7.209173 / 7.213288 | 38.1 | 6.842988294 | | 15.6 | 834 / 0 |
| without the stall rule (M4) | 7.178063194 | −0.005% | 7.209173 / 7.213288 | 91.7 | 6.842695660 | −0.004% | 73.0 | 825 / 0 |
| without the main-module step (M2) | 7.201780105 | +0.33% | 7.209173 / 7.213288 | 13.1 | 6.876747299 | +0.49% | 13.2 | 643 / 2450 |
| without the like-for-like comparison (M1) | 7.178440714 | −0.000003% | 7.209299 / 7.326034 | 39.7 | 6.842988294 | 0 | 15.5 | 834 / 0 |
| without the group move (M3) | 7.211494649 | +0.46% | 7.283582 / 7.286082 | 12.9 | 6.860446823 | +0.26% | 14.5 | 861 / 0 |

The lookup (M0) changes no codelength: one trial 98.5 → 61.1 s standard and 102.4 → 58.4 s `--regularized`.
The stall rule gives up 0.005% in bits for 54 to 57 s of repair (8% to 9% of a run). The main-module step and
the group move make the gain, and they add up: 0.33% + 0.46% against a total of 0.76% below the tip
(standard), 0.49% + 0.26% against 0.75% (`--regularized`). With the group move in place the like-for-like comparison
changes one trial of ten on this network, the worst standard one (7.326 against 7.213 bits), and neither the
best nor the median; on the tip's pipeline it decided 8 of 10 trials.

**The suite** (332 configurations, tip against final build, the sweep alone on the machine): no codelength is
more than 0.1% worse. 139 are better (31 by more than 0.1%), 25 worse (largest +0.073%), 168 the same; mean
−0.028% in bits. Instructions −0.28% summed, median −0.06% over the 296 rows above 0.3G (5th to 95th
percentile −3.6% to +5.1%); seconds +0.04% summed (845.3 → 845.6 s).

| group | rows | better in bits (by > 0.1%) | worse (by > 0.1%) | mean Δ bits | Δ instructions, summed | Δ seconds, summed |
|---|--:|--:|--:|--:|--:|--:|
| standard `-N10` | 29 | 8 (2) | 3 (0) | −0.013% | −0.07% | +0.93% |
| two-level `-2 -N10` | 29 | 13 (3) | 4 (0) | −0.026% | −0.19% | −0.64% |
| single trial `-N1` | 44 | 14 (3) | 5 (0) | −0.018% | +0.26% | +1.49% |
| overlapping family | 140 | 84 (11) | 8 (0) | −0.026% | −1.00% | −0.36% |
| `--regularized` / recorded teleportation | 46 | 11 (10) | 1 (0) | −0.072% | +1.46% | −0.43% |
| `-F -N10` | 22 | 7 (2) | 3 (0) | −0.017% | −0.03% | +0.95% |
| `-F -N1` | 7 | 2 (0) | 0 | −0.004% | −1.79% | −1.54% |
| `--non-redundant` | 15 | 0 | 1 (0) | +0.0002% | +0.06% | +0.66% |

Only memory and metadata networks change in bits: wikispeedia on 13 rows (−0.21% to −0.51%), air30k (meta)
`-2` (−0.22% and −0.24%), om2_N256_E50k (−0.05% to −0.42%), the rest of the overlapping family within ±0.14%,
air30k and air30k (reg.) within −0.02% to +0.07%. By commit on the 152 single-trial rows and six `-N10` rows
of air30k and malaria (each build against the one before it):

| commit | codelengths the same / better / worse | mean Δ bits | largest gain / loss in bits | Δ instructions, summed (5th to 95th percentile) |
|---|--:|--:|--:|--:|
| lookup (all 332 rows) | 332 / 0 / 0 | 0 | – | −1.59% (−4.4% to +0.2%) |
| stall rule (all 332 rows) | 313 / 0 / 19 | +0.0010% | – / +0.066% | −0.76% (−3.5% to +0.1%) |
| main-module step | 94 / 64 / 0 | −0.023% | −0.44% / – | +2.65% (−0.4% to +5.4%) |
| like-for-like comparison | 152 / 5 / 1 | −0.0009% | −0.14% / +0.18% | +0.04% (−0.4% to +0.4%) |
| group move | 136 / 8 / 14 | −0.0030% | −0.28% / +0.076% | +1.79% (−1.2% to +16.7%) |

The like-for-like comparison's one loss is wikispeedia `-2d --recorded-teleportation -N1` (+0.18% in bits at −49% in
instructions; the row ends −0.40% against the tip), its gain om2_N256_E100k `-d -N1` (−0.14% at +8%).

Single trials over many seeds against the tip: om4_N256_E100k `-2d -N1` better on 50 of 50 (mean −0.029% in
bits); om2_N256_E50k `-2d --regularized -N1` on 30 of 30 (−0.262%); om8_N256_E100k `-2d -N1` on 26 of 30,
worse on 4, none by more than 0.1% (−0.014%); air30k `-2 -d --regularized -N1` on 22 of 40, worse on 18
(+0.003%), and against the build without the group move better on 16, worse on 18 (+0.005%): the group move
changes which partition an air30k (reg.) trial ends in, not how good it is, and the suite's seed lands +0.03%
to +0.07% above the tip on its three `-N10` rows.

What costs, by kind (instructions; rows above +1%):
- **Pays for bits** (15 rows, more than 0.1% better in bits): three wikispeedia single trials +22% to +65%
  (0.03 s to 0.06 s more) for −0.30% to −0.51%; four wikispeedia `-N10` rows +3.0% to +8.6% for −0.21% to
  −0.35%; air30k (meta) `-2` +6.8% and +9.2% for −0.22% and −0.24%; om2_N256_E100k `-d -N1` +6.8% for −0.14%;
  om2_N256_E50k `-2d -N1` +1.5% for −0.13%; om5_N256_E100k `--regularized -N1` +1.1% and +1.2% for −0.11%.
- **Pays for little** (25 rows, less than 0.1% better): 20 single trials of the family at +1.3% to +13.1%
  (median +3.6%) for 0.0004% to 0.033% in bits (median 0.020%); 3 `-N10` rows at +1.1% to +2.9% for 0.010% to
  0.023%; 2 planted rows (below). Over the 117 single-trial rows that are not planted: instructions +0.62%
  summed, seconds +1.68%, −0.033% in bits (mean).
- **Pays for nothing** (10 rows, the same or a worse codelength): om8_N256_E100k planted +20.4% (+0.003% in
  bits; the group move +16.6%, the main-module step +5.6%); om7_N256_E100k `--regularized -N1` +3.0% and +2.3%
  (+0.002%); air30k (meta) standard, `-F` and its `--regularized` row +2.6% to +2.9% (+0.007% to +0.008%: the
  group move, +3.1% and +0.008% by itself); malaria `-2` +2.5% (same bits: the step +1.0%, the group move
  +1.9%, and nothing they move survives the gate); om8_N256_E50k and om7_N256_E50k `-2d -N1` +1.7% and +1.5%
  (same bits: the re-tune with the candidate runs and nothing it moves survives); air30k (reg.)
  `--non-redundant` +1.3% (same bits, the group move).
- The seven planted rows that start a search (`-2d -c`) go both ways, since the repair of a planted seed
  takes another path: om2_N256_E50k +18.6%, om7_N256_E100k +20.2%, om8_N256_E100k +20.4% in instructions, om4,
  om5 and om6 at E100k −22% to −28%, all within ±0.05% in bits; the 35 planted rows together −1.56%.
- In seconds, the 60 rows whose sweep seconds moved most, re-timed as the minimum of 5, interleaved: 32 are
  more than 1% slower; 11 of them for more than 0.1% in bits, 18 for less, 3 for nothing (om8_N256_E100k
  planted +24%, air30k (meta) `-F` +4.9%, om7_N256_E100k `-d --regularized -N1` +3.2%).

**The feature build** (multilayer input under `--regularized` needs it; tip `3d384b95` against final
`6b28619b`, [`bench-feature-sync.py`](bench-feature-sync.py) alone on the machine): OO gives the same
codelength on its 27 rows with both builds. Of the 33 columnar rows 9 change in bits, all better; the 24
others are bit-identical at −6.4% to +1.7% in instructions; summed over the 33, instructions +5.2% and
seconds +7.4%.

| network | search | Δ bits | Δ instructions | of which like-for-like comparison | of which group move | time (s) | new against OO (bits) |
|---|---|--:|--:|--:|--:|--:|--:|
| malaria | `-N10` | −0.030% | −0.9% | +1.1% | −2.5% | 0.528 → 0.528 | −0.27% |
| malaria | `-2 -N10` | −0.030% | −0.3% | +2.2% | −2.9% | 0.475 → 0.482 | −0.27% |
| malaria | `-N1` | −0.044% | +12.3% | −8.7% (+0.18% in bits) | +22.2% (−0.22%) | 0.242 → 0.282 | −0.33% |
| Jelena synthetic 0% | `-N10` | −0.014% | +6.0% | +2.2% | +3.0% | 0.717 → 0.747 | −0.004% |
| Jelena synthetic 0% | `-2 -N10` | −0.014% | +12.2% | +5.1% | +6.6% | 0.651 → 0.737 | −0.004% |
| Jelena synthetic 0% | `-N1` | −0.014% | +4.3% | +2.2% | +1.8% | 0.231 → 0.246 | −0.014% |
| Jelena synthetic 50% | `-N10` | −0.023% | +5.7% | +2.0% | +3.5% | 0.534 → 0.593 | −0.024% |
| Jelena synthetic 50% | `-2 -N10` | −0.023% | +11.1% | +6.1% | +5.3% | 0.545 → 0.622 | −0.024% |
| Jelena synthetic 50% | `-N1` | −0.061% | −0.8% | −0.1% | −1.9% | 0.171 → 0.175 | −0.057% |

By commit, summed over the 33 rows on a feature build of each: lookup −0.16%, stall rule +0.02%, main-module
step +0.38%, like-for-like comparison +1.83% (one codelength changes, malaria `-N1`), group move +3.03% (it makes the
nine gains). The two Jelena networks pay 4% to 12% in instructions for 0.014% to 0.023% in bits, a third to
more than half of it for the like-for-like comparison at the same codelength.

**Left open, each its own change:**
- *The winner's tree is built more than once.* Every trial builds it, and a repaired winner is built and
  written a second time (above). This is what the single trials pay.
- *The trials under `--regularized` are not repaired.* A columnar trial on the journal network ends 0.06%
  above an OO trial with about 2,400 single-state modules; only the winner gets the main-module step. Offering
  it in the trials is what forms 1 and 2 did, and both took from the merge what it works with.
- *A winner with more than two levels does not get the step*: `deepRepairHierarchicalStack` has no leaf
  re-tune that offers targets. Metadata has no such candidate either (`MetaCorrection` proposes nothing).
- *The group move runs in every round of the repair* as the split's first piece source, which is about 40% of
  the repair's time on the journal network, and it is neutral on air30k (reg.) (+0.005% in bits over 40 seeds).
- *The like-for-like comparison (M1) earns little on the final build*: one trial of ten on the journal network, five
  better and one worse codelength on 158 suite rows, and +1.8% in instructions on the feature build's rows.
  It is the correct comparison; whether it is worth its sweep is undecided.
- *State nodes without flow* end as single-state modules in the standard flow model in both engines.
- *The benchmark set has no large, dense memory network.* Every memory network in it fits the dense array of
  M0, so the set could not show the fallback, and none has the link density at which M1 to M3 show. The 400-
  journal network (117,488 state nodes, 270 MB, about 9 s per trial) shows all of them; the 200-journal one
  (32,839 state nodes, 65 MB) fits the dense array and shows M2 and M3.
- *No small network reproduces M1, M3 or the repair's last step*, so none of them has a pinned test; the
  lookup and the candidate have theirs (`test_columnar_mem_correction.cpp`).

**Lessons.**
- Read the trials, not the best of ten. Form 1 of M2 made two of five trials 1.2% worse and the best of ten
  improved. The median and the worst trial, and a single trial over tens of seeds, show what the best hides.
- A network that is slower in seconds at fewer instructions is a memory-access problem: sample the call stack
  before reading the search.
- A candidate can be right for the node and wrong for the search. The main module is where 98% of OO's
  fine-tune moves go, and offered before the module merge it leaves the merge nothing to join. Check what the
  next operator does on the partition a new move leaves.
- A rule about the repair holds for every winner that reaches it, and a hierarchical run with a two-level
  winner reaches the two-level repair. Loop 2 was checked on `--two-level` rows only and a pinned test caught
  it.
- A cost that appears with a step is not always the step's. The step's own stage took 31 ms; the run paid for
  a second tree. A build that runs the stage and discards its result separates the two.
- Four runs of this network at once swap (about 26 GB of swap in use; the last trials took up to four times
  as long). Two at a time gave the same bits and usable seconds.

### F88 — Batched move sweeps for `--inner-parallelization`: in the two-level search shorter on every seed on directed input and as short on undirected, not usable as the hierarchical bottom (2026-12-20)

**Question.** The columnar move loop has no parallel region, and `--inner-parallelization` did nothing
under `-C`. GPU Louvain/Leiden (cuGraph) run the move step as: every vertex proposes from one
snapshot, a rule that needs no recheck keeps a subset, the kept moves are applied together. Does that
carry to the map equation, and at what cost in bits?

**The sweep** (`ColumnarTwoLevel::batchedMoveSweeps`, ahead of the sequential sweeps, on a level of at
least 10 000 units, base flow model, no corrections): propose in parallel from one snapshot → select →
write the kept targets and rebuild every module aggregate from the assignment → gate on the rebuilt
codelength, undoing a sweep that does not lower it. Batched sweeps count toward `kCoreLoopLimit` and
leave at least one sequential sweep. Nothing in a sweep depends on a visit order or on the thread
count, so a run returns the same partition on 1 thread and on 8.

**Exactness.** Rebuilt aggregates against the incremental path (`seedAssignment`): 3e-17 on the
aggregates and 7e-15 on the codelength, every sweep of a word_assoc run, each selection rule. The check
stays in the code under `COLUMNAR_DEBUG`.

**Selection rules tried** (probe builds, `-d -N1`, 8 threads, arm against the tip on the same seed, 20
seeds; bits = mean paired codelength change ± its standard error, positive is longer; time =
`timing.total_s` over the tip's):

| rule | network | `-C -2` bits | longer in | time | `-C` bits | longer in | time |
|---|---|--:|--:|--:|--:|--:|--:|
| module id, up first (cuGraph's) | word_assoc | +0.107 ± 0.015% | 19/20 | 0.91× | +0.295 ± 0.171% | 19/20 | 0.91× |
| | web-NotreDame | −0.233 ± 0.016% | 0/20 | 0.86× | −0.181 ± 0.086% | 7/20 | 0.87× |
| module id, down first | word_assoc | −0.177 ± 0.019% | 0/20 | 0.93× | +0.535 ± 0.118% | 20/20 | 0.91× |
| | web-NotreDame | −0.407 ± 0.016% | 0/20 | 0.82× | +0.077 ± 0.065% | 10/20 | 0.86× |
| **module flow, larger first** | word_assoc | **−0.259 ± 0.018%** | **0/20** | 0.93× | +0.321 ± 0.384% | 15/20 | 1.15× |
| | web-NotreDame | **−0.292 ± 0.016%** | **0/20** | 0.88× | −0.546 ± 0.074% | 2/20 | 0.88× |

"Up/down" keeps the proposals in one direction of a total order on the modules and alternates the
direction, so no two units swap modules. Ordered by module id the result hangs on how the input numbers
its nodes: which direction goes first changes word_assoc's sign. Ordered by the snapshot's module flow
(into the larger module first) it does not, and it is shorter than the sequential loop on 20 of 20 seeds
on both networks in the two-level search. That is the rule in the code.

**Rejected: keep only moves that share no module.** The one rule whose kept gains are exact keeps 923
of 23 122 proposals in word_assoc's first sweep (4.0%) and never more in the next six; the codelength
crawls (13.893 → 12.693 in seven sweeps, where up/down reaches 11.797). The object-oriented engine's
inner parallelisation says the same from the other side: only 15.4% (web-NotreDame) and 20.7%
(word_assoc) of its proposals reach the commit with both modules untouched, and of the 64–71% it
rechecks serially, 80–87% are accepted anyway. Most conflicts are harmless.

**Rejected: keep every proposal.** From singletons the first sweep moves all 23 122 units and gains
0.028 bits (13.8927 → 13.8645): each unit joins the module its neighbour is leaving. The gate undoes
the second sweep.

**Rejected: a donor/receiver bit per module per sweep.** Keeps a quarter of the proposals; on
web-NotreDame `-C -2` it was longer on 3 of 3 seeds (+0.087%) where up/down was shorter.

**Not usable as the hierarchical bottom, cause not found.** Under `-C` the only eligible move loop is
the one that builds the bottom (one call on word_assoc). No rule is at least as short as the sequential
bottom on both networks (table), and word_assoc is longer on 15 to 20 of 20 seeds under each. Two
causes tested and refuted on word_assoc `-C`, 20 seeds, module id down first (+0.535%):
- *the sweep cap* — batched sweeps outside `kCoreLoopLimit`, then the full ten sequential sweeps:
  +0.439 ± 0.118%, longer on 20/20;
- *too long a batched phase* — ending it once a sweep keeps under 5% / 20% of the units:
  +0.450% / +0.342%, each longer on 20/20.
The batched arms' own seed spread is 0.016–0.06% against the tip's 0.51%: the batched bottom is almost
the same on every seed, and the hierarchy built on it is worse than on any of the sequential ones. So
the flag is wired to the two-level search only (`setupColumnarOptimizer`), and `-C` with the flag is
the same run as without it.

**A three-seed reading had the wrong sign.** The first probe reported web-NotreDame `-C` as longer on
3 of 3 seeds (+0.304%). Over 20 seeds the same arm is −0.181 ± 0.086%, longer on 7. The tip's own seed
spread there is 0.29%.

**The flag as built** (`-C -2 -N1`, OPENMP=1, tip `280a1038` md5 `87887f1f` against this change md5
`b35ab0fb`, 20 seeds, interleaved, `columnar_wip/bench-batched-moves.py`; bits = mean paired change
± its standard error; time and search = `timing.total_s` and `trial_optimize_s` over the tip's on the
same seed, median over the seeds):

| network | read as | bits | shorter in | 1 thread: time | search | 8 threads: time | search |
|---|---|--:|--:|--:|--:|--:|--:|
| word_assoc (23 132 nodes) | directed | −0.259 ± 0.018% | 20/20 | 1.54× | 1.63× | 0.91× | 0.89× |
| web-NotreDame (325 729 nodes) | directed | −0.292 ± 0.016% | 20/20 | 1.14× | 1.20× | 0.87× | 0.81× |
| word_assoc | undirected | −0.063 ± 0.010% | 18/20 | 1.26× | 1.28× | 0.81× | 0.78× |
| web-NotreDame | undirected | −0.006 ± 0.006% | 11/20 | 0.97× | 0.96× | 0.77× | 0.72× |

The selection rule was chosen on the directed reading; the undirected rows were measured afterwards,
once, on the finished code. There the batched sweeps reach the sequential codelength (no seed more
than 0.037% longer) and the gain is time. Directed at two and four threads: 1.17× and 0.96× on
word_assoc, 0.96× and 0.90× on web-NotreDame. The codelength is the same at every thread count.

Without the flag the new binary is the tip on every one of those seeds, and `-d -C` with the flag is
`-d -C` without it (5 of 5 seeds on both networks). The flag-off path over the benchmark set: 332 of
332 columnar configurations identical in codelength and tree, instructions −0.03% summed
(`bench-identity.py` and `bench-sync.py`). An undirected
flagged run's codelength is the object-oriented engine's score of its partition on both networks, to
the ten digits printed.

**Where the time goes.** On one thread the batched phase costs time on three of the four rows (a
sweep recomputes every aggregate and keeps only the moves in one direction), so it is not a default:
the flag trades that for the bits, or for the wall time on a machine with threads to spare. On eight
threads the search is still 0.72× to 0.89× of the sequential one: the rest is the sequential sweeps
that finish the loop, the aggregation and the levels under 10 000 units, none of which this change
touches.

**Left open, each its own change:**
- *Why the batched bottom is a worse base for the hierarchy* on word_assoc, and whether a bottom built
  for the hierarchy (finer, or seeded per sweep) removes it.
- *The rest of the search*: the aggregation (`consolidateToNextLevel`) and the sequential
  tail are single-threaded.
- *An apply step that updates only the modules a kept move touches*, instead of recomputing every
  aggregate: the one-thread cost of a batched sweep.
- *Recorded teleportation and the corrections* keep the sequential loop: a batched sweep prices a move
  by link flow alone.
- *`--parallel-trials`* switches the flag off inside its workers, as it does for the object-oriented
  engine, so a flagged run's trials differ between the two ways of running them.

### F88 addendum — The batched sweeps are replaced by F89, and what the word_assoc hierarchy was about (2026-12-22)

F88's design served one case: the two-level search on a level of 10 000 units or more, for the base
flow model without corrections. F89 replaces it with a change to the one move loop, which serves every
search, level, flow model and correction. `batchedMoveSweeps` and `bench-batched-moves.py` are gone.

**Why the batched bottom was a worse base for the hierarchy on word_assoc, in part.** The hierarchical
search on word_assoc ends in one of two places, about 2.2% apart (near 11.70 and near 11.44 bits). Over
100 seeds the tip reaches the shorter one on 10 and F89's loop on 11, and within each of the two the
mean codelengths agree. F88's batched bottom hardly varies with the seed (0.016–0.06% spread against
0.51%), so it would seldom or never draw the shorter one. A 20-seed mean is then mostly a count of how
many seeds drew it: with one in ten, the standard error of that count alone is worth 0.15%. That
accounts for part of F88's +0.3% to +0.5%, not for "longer on 15 to 20 of 20 seeds". Not checked by
rerunning the batched bottom.

**What is given up.** F88's sweep is shorter in the *directed two-level* search, and F89 is not: −0.259%
on word_assoc and −0.292% on web-NotreDame (20 seeds each), at 1.54 and 1.14 times the time on one
thread. Undirected, F88's −0.063% on word_assoc is gone too; on web-NotreDame it had none. Two ways to
keep the gain inside the one loop were tried on word_assoc `-d -C -2`:
- *In the first sweep, join only a module with more flow than the unit's own:* −0.04% or +0.24%
  depending on how the rest of the sweep is run.
- *Price the first sweep from the state it starts in:* at best −0.089% directed and nothing undirected.
The gain needs a whole phase of sweeps in which every unit moves from the same state.

### F89 — One move loop that prices moves on several threads, for every search, network and objective; and module terms that are kept instead of recomputed (2026-12-22)

**Question.** Can `--inner-parallelization` work the same way whatever the options and the data, without
a separate sweep for the case that is easy to parallelise?

**The loop** (`ColumnarTwoLevel::moveLoopWith`). A visit of a unit now has two halves. *Pricing* picks the
unit's best module and only reads the search state. *Settling* carries the move out. With the flag, the
next units of the shuffled sweep that may want to move are priced side by side (a *round*), and then
settled one at a time in sweep order. A priced move is kept if no neighbour of the unit has moved since
and the move, priced again against the current modules, still shortens the codelength. Otherwise the unit
is visited anew on the spot. So every kept move is an exact improvement of the whole objective,
corrections and recorded teleportation included, and the loop needs no case for any of them.

- *The second price is free*: settling computes the same logarithms to update the running terms.
- *The corrections* had to stop writing while they price: the per-unit caches in the memory and metadata
  corrections moved to the caller (`VisitCache`), and the search for a physical node's main module to a
  step before the round (`prepareMoveTargets`).
- *Round size*: the number of units at which about 1/8 of the round would have to be priced again,
  estimated from the links per unit and the share of units that moved lately. Below 128 the loop visits
  units one by one. From 0.06 to 0.25 the search time at eight threads differs by a few percent.
- *The thread count is not read anywhere in this*, so a run returns the same partition on 1 thread and on
  8. A trial worker of `--parallel-trials` therefore keeps the flag on its one thread, and a run's trials
  are the same with and without `--parallel-trials`.
- *Sub-searches* take the setting from the search they belong to (`RunContext`), so the hierarchical
  search prices ahead at every level that is large enough.

**Codelength with the flag** against the tip on the same seed (20 seeds, 60 for om5_N256_E100k `-d`; mean
paired change ± its standard error). With the flag a unit can be priced before an earlier unit's move is
carried out, so each seed ends in another partition; the question is whether it is a worse one.

| network | flags | bits | | network | flags | bits |
|---|---|--:|---|---|---|--:|
| word_assoc | `-d -C -2` | −0.019 ± 0.010% | | air30k (meta) | `-C` | −0.257 ± 0.243% |
| word_assoc | `-d -C` | +0.126 ± 0.124% | | malaria | `-C` | +0.029 ± 0.023% |
| word_assoc | `-C -2` | −0.004 ± 0.009% | | malaria | `-C -2` | −0.000% |
| word_assoc (pref. 25) | `-d -C -2` | +0.005 ± 0.011% | | powergrid | `-C` | −0.001 ± 0.030% |
| word_assoc | `-d -C -2 --recorded-teleportation` | +0.005 ± 0.005% | | powergrid | `-C -2` | −0.049 ± 0.033% |
| web-NotreDame | `-d -C -2` | +0.008 ± 0.005% | | polblogs | `-d -C` | −0.083 ± 0.225% |
| web-NotreDame | `-d -C` | −0.049 ± 0.071% | | netscience | `-C` | +0.003 ± 0.003% |
| air30k | `-C` | +0.008 ± 0.029% | | netscience (pref. 50) | `-C -2` | −0.251 ± 0.198% |
| air30k | `-C -2` | −0.034 ± 0.027% | | wikispeedia | `-C -2d` | +0.046 ± 0.048% |
| air30k | `-C --regularized` | −0.014 ± 0.010% | | wikispeedia | `-C -d` | +0.084 ± 0.075% |
| om5_N256_E100k | `-C -2d` | −0.006 ± 0.457% | | om5_N256_E100k | `-C -d` | +0.054 ± 0.042% |

web-NotreDame `-d -C -2 --recorded-teleportation` is −0.003 ± 0.006%. None is further from zero than 1.9
standard errors. word_assoc `-d -C --recorded-teleportation` and
om7_N256_E50k `-C -d --regularized` return the tip's codelength on every seed.

**Seconds with the flag** (`OPENMP=1` builds, 10-core machine, `-N1`, seeds 1 and 2, minimum of 4 runs
spread over the session; search = `trial_optimize_s` over the tip's):

| network | flags | tip, s | flag off | 1 thread | 2 | 4 | 8 |
|---|---|--:|--:|--:|--:|--:|--:|
| word_assoc | `-d -C -2` | 0.296 | 0.82 | 0.95 | 0.74 | 0.62 | 0.60 |
| word_assoc | `-C -2` | 0.358 | 0.82 | 0.93 | 0.75 | 0.63 | 0.60 |
| word_assoc | `-d -C` | 0.241 | 0.83 | 0.88 | 0.77 | 0.71 | 0.73 |
| air30k | `-C` | 0.347 | 0.84 | 0.89 | 0.76 | 0.68 | 0.67 |
| air30k | `-C --regularized` | 0.361 | 0.83 | 0.89 | 0.77 | 0.69 | 0.67 |
| air30k (meta) | `-C` | 0.694 | 0.88 | 1.08 | 0.87 | 0.77 | 0.73 |
| malaria | `-C` | 0.362 | 0.72 | 0.73 | 0.68 | 0.65 | 0.65 |
| om5_N256_E100k | `-C -2d` | 0.580 | 0.96 | 1.05 | 0.82 | 0.70 | 0.66 |
| web-NotreDame | `-d -C -2` | 1.737 | 0.95 | 1.04 | 0.75 | 0.61 | 0.55 |
| web-NotreDame | `-d -C -2 --recorded-teleportation` | 1.544 | 0.94 | 1.21 | 0.86 | 0.71 | 0.63 |
| web-NotreDame | `-d -C` | 1.718 | 0.91 | 0.98 | 0.89 | 0.85 | 0.89 |

F88's sweep, at eight threads and on the two directed two-level rows it served, took 0.89 and 0.81.

**What limits it** (profiled before the module terms below were kept, so the seconds are somewhat high for
the final code). On web-NotreDame `-d -C -2` eight threads cut the pricing from 1.22 s to 0.26 s; the
settling, about 0.22 s, stays on one thread. Between 2% and 7% of the priced units have to be priced
again because a neighbour moved, and at most 0.1% because the move no longer pays. The aggregation
between passes is 1% of the time there and 8% on word_assoc, so making it parallel would buy little.
`-d -C` on web-NotreDame gains least: it is some 21 000 small searches, and only 61% of the visits are in
a level large enough to price ahead. Running those searches side by side would be a change of its own.

**Module terms that are kept.** The rewrite cost the flag-off search +1.65% in instructions over the 332
configurations of the benchmark set (3% to 4% on the memory networks) for no gain in bits, since pricing
is now a function several threads can call. The first sample of nine configurations had no memory network
with the flag off and read +0.3%. What pays for it: a candidate module's three codelength terms (its enter
flow, its exit flow, its flow and exit flow together, each times its logarithm) depend on the module alone,
and every unit linked to it computed them again. They are now kept with the module's flows
(`columnar::ModuleFlow`) and rewritten when a move changes them. A candidate takes 4 logarithms instead
of 7, a move 7 instead of 13, and every value is the one computed before.

| against the tip, flag off, 332 configurations | codelength and tree | instructions |
|---|---|--:|
| the new loop alone | 332 identical | +1.65% |
| the new loop with kept terms | 332 identical | −9.82% |

Seconds over the same configurations: −7.2% summed (`bench-sync.py`, `OPENMP=0`, md5 `6ddd0e25` against the
tip's `d18e5782`), and no configuration above 0.3 s more than 1% slower after re-timing.

**Tried and dropped:** room for the candidates made ahead of the link loop instead of checked per link
(no change in instructions); two dense arrays per thread instead of one slot number per unit and a short
candidate list (0.1% fewer instructions, four times the memory: 16 bytes per unit and thread against 4).

**Left open:** settling on one thread, and the small sub-searches of `-C` one after another.

### F89 addendum — The aggregation's share was undercounted (2026-12-24)

F89 says that aggregation is 1% of the time on web-NotreDame `-d -C -2` and 8% on word_assoc, "so making
it parallel would buy little". That counted one of the two functions that aggregate
(`consolidateToNextLevel`, inside the two-level search) and not the other (`ColumnarBoundaryFlow::aggregate`,
which builds the hierarchy's levels). Both together take 2% to 17% of a trial's CPU time: word_assoc
`-d -C -2` 11% and `-d -C` 17%, air30k `-C -2` 8% and `-C` 11%, web-NotreDame `-d -C -2` 2% and `-d -C` 9%,
malaria `-C` 6%, science2001 `-d -C -2` 9%, wikispeedia `-d -C` 12%.

### F90 — One aggregation without a hash for the search and the hierarchy; and what a search made only of batches costs (2026-12-24)

Two questions from the follow-up to #1531: can the aggregation run on several threads, and can batches of
moves replace the part of the move loop that carries moves out one at a time? The second decides whether
the search could run on a GPU.

**Aggregation.** Aggregating turns the modules of one level into the units of the next and sums the links
between them. Two functions did it, each with its own hash map from a pair of modules to a flow. Now both
call one (`ColumnarBoundaryFlow::aggregateLinksAndLayers`):
- The units are grouped by module with a counting sort.
- Each module's outgoing links are summed in a table with one slot per module, so there is no hash.
- The incoming links are the same rows turned around. A first version gathered them from the units'
  incoming links in a second pass. That was slower than the hash on om8_N256_E50k `-C -d` (56 against
  40 ms), where the levels are small and dense, and slower than turning the rows around everywhere.

CPU time of all aggregation in one trial, one thread, minimum of 5 interleaved runs, seed 123:

| network | flags | hash, ms | now, ms | |
|---|---|--:|--:|--:|
| word_assoc | `-d -C` | 26.3 | 8.5 | 3.1x cheaper |
| air30k | `-C` | 33.4 | 15.6 | 2.1x |
| om5_N256_E100k | `-C -d` | 76.1 | 40.2 | 1.9x |
| web-NotreDame | `-d -C` | 148.7 | 99.7 | 1.5x |
| wikispeedia | `-C -d` | 4.9 | 3.3 | 1.5x |
| web-NotreDame | `-d -C -2` | 30.2 | 22.0 | 1.4x |
| om8_N256_E50k | `-C -d` | 39.9 | 41.4 | the same |

*Several threads.* The summing was also written for several threads, each taking a range of the modules.
From one to eight threads the aggregation's wall time went from 99 to 75 ms on web-NotreDame `-d -C`, 23 to
18 on `-d -C -2`, 9.4 to 6.7 on word_assoc `-d -C` and 16 to 12 on air30k `-C`: 0.4% of a trial on
web-NotreDame `-d -C -2` and about 1.5% on the other three. The steps around the summing stay on one thread,
and most levels are too small to share. It takes some 115 more lines of source, a new header and an argument
through the hierarchy, and running out of memory inside the parallel part ends the process instead of
giving an error, so it was left out.

*The incoming links* are the outgoing ones turned around on every level, and four places did that by hand
(aggregation, the sub-networks, and the leaf level from the network and from the leaf nodes). It is now one
method, `ColumnarLevel::fillIncomingLinks`, with the same codelength on all
332 rows at +0.1% instructions. It also trims the outgoing links, which are appended one by one: without
that a level keeps up to 36 bytes per link instead of 24.

The links of a unit now come in another order, so ties between equally good moves can fall the other way.
Over 20 seeds (`-N1`, no flag, mean paired change ± its standard error):

| network | flags | bits | seeds with the same codelength | instructions |
|---|---|--:|--:|--:|
| powergrid | `-C` | −0.027 ± 0.035% | 0 of 20 | −2.4 ± 0.2% |
| powergrid | `-C -2` | −0.043 ± 0.017% | 0 of 20 | −0.7 ± 0.8% |
| word_assoc | `-d -C` | 0 | 20 of 20 | −6.1 ± 0.1% |
| word_assoc | `-d -C -2` | 0 | 20 of 20 | −5.7 ± 0.1% |
| air30k | `-C` | 0 | 20 of 20 | −6.6 ± 0.04% |
| malaria | `-C` | 0 | 20 of 20 | −3.6 ± 0.1% |
| om2_N256_E50k | `-C -2d` | −0.012 ± 0.020% | 2 of 20 | −6.1 ± 6.5% |
| om2_N256_E50k | `-C -d` | +0.003 ± 0.002% | 18 of 20 | −7.6 ± 0.4% |
| om7_N256_E50k | `-C -d` | −0.016 ± 0.021% | 0 of 20 | −3.3 ± 2.4% |
| om8_N256_E50k | `-C -d` | −0.010 ± 0.017% | 0 of 20 | −3.7 ± 2.1% |
| om5_N256_E100k | `-C -d` | 0.000 ± 0.000% | 18 of 20 | −8.2 ± 0.7% |
| web-NotreDame | `-d -C -2` | −0.001 ± 0.001% | 4 of 20 | −0.6 ± 0.2% |
| web-NotreDame | `-d -C` | −0.015 ± 0.044% | 0 of 20 | −3.0 ± 0.2% |

No configuration gets longer by more than 1.4 standard errors, and powergrid `-C -2` gets shorter by 2.5.
Over the 332 columnar rows of the benchmark set at seed 123, 275 keep their codelength, 25 get shorter and 32
longer, from −0.175% to +0.077% in bits, at −4.2% instructions and −2.5% seconds summed. The 10 rows with
more than 1% more instructions take another path through the search, up to +14% on om8_N256_E50k
`-C -d -N1`; over 20 seeds that configuration takes 4% fewer. Seconds on the om family vary by 30% or more
between runs of one binary on a busy machine, so a row that reads 10% slower there says nothing until its
cycles are compared over many runs.

**A search made of batches** (a throwaway experiment, not in the code). A *batch* is a set of units that
are priced from one state of the search and whose moves are then carried out together, as a GPU would do
it. A batch that does not shorten the codelength is undone. Mean change in bits against the current search,
seeds 11 to 30:

| network | flags | 64 batches per sweep | batches of 128 units or more, every level | the same, but levels under 1 024 units one unit at a time, at most 10 sweeps |
|---|---|--:|--:|--:|
| word_assoc | `-d -C -2` | +0.016 ± 0.016% | +0.016 ± 0.017% | +0.016 ± 0.017% |
| word_assoc | `-d -C` | +0.225 ± 0.163% | +0.339 ± 0.191% | +0.095 ± 0.200% |
| word_assoc | `-C -2` | −0.002 ± 0.011% | −0.007 ± 0.013% | −0.001 ± 0.014% |
| word_assoc (pref. 25) | `-d -C -2` | +0.014 ± 0.020% | **+145 ± 15%** | +0.003 ± 0.021% |
| word_assoc | `-d -C -2 --recorded-teleportation` | +0.010 ± 0.006% | +0.009 ± 0.007% | +0.009 ± 0.007% |
| air30k | `-C` | −0.018 ± 0.021% | **+1.24 ± 0.07%** | +0.028 ± 0.020% |
| air30k | `-C -2` | +0.014 ± 0.028% | +0.045 ± 0.029% | +0.015 ± 0.024% |
| air30k (meta) | `-C` | −0.533 ± 0.410% | **+1.23 ± 0.22%** | −0.485 ± 0.303% |
| malaria | `-C` | −0.105 ± 0.111% | −0.155 ± 0.102% | −0.345 ± 0.092% |
| malaria | `-C -2` | −0.010 ± 0.047% | −0.077 ± 0.066% | −0.013 ± 0.074% |
| powergrid | `-C` | +0.016 ± 0.025% | **+11.4 ± 0.2%** | −0.011 ± 0.024% |
| powergrid | `-C -2` | −0.021 ± 0.021% | +0.051 ± 0.013% | −0.005 ± 0.015% |
| polblogs | `-d -C` | +0.147 ± 0.270% | **+1.31 ± 0.25%** | −0.360 ± 0.218% |
| netscience | `-C` | +0.010 ± 0.005% | **+2.35 ± 0.10%** | −0.017 ± 0.010% |
| wikispeedia | `-C -d` | +0.012 ± 0.090% | **+1.76 ± 0.13%** | −0.059 ± 0.073% |
| om5_N256_E100k | `-C -d` | +0.050 ± 0.094% | **+1.49 ± 0.12%** | **+0.175 ± 0.076%** |

- *64 batches per sweep* cost no bits beyond 2 standard errors (netscience +0.010 ± 0.005%), but on a level of 1 000 units a batch is 16 units,
  which is no work for a parallel region. 16 batches per sweep already cost +0.270 ± 0.070% on
  om5_N256_E100k `-C -d`.
- *Batches large enough to be worth a parallel region on every level* lose 1% to 145% on 8 of the 16 rows. A small level then
  moves in one or two batches, and units that all want to join each other's modules swap places.
- *Keeping small levels one unit at a time* repairs that, except on om5_N256_E100k `-C -d`. web-NotreDame,
  not in the table, reads −0.025 ± 0.011% (`-d -C -2`) and −0.060 ± 0.045% (`-d -C`).

*Seconds* (`trial_optimize_s` over the merged search without the flag, seeds 1 and 2, minimum of 4 spread
runs, both arms with the hash aggregation; "one at a time" is the merged loop with the flag (F89), "batches"
the last column above):

| network | flags | no flag, s | one at a time, 1 thread | batches, 1 thread | one at a time, 8 | batches, 8 |
|---|---|--:|--:|--:|--:|--:|
| word_assoc | `-d -C -2` | 0.456 | 1.08 | 1.00 | **0.73** | 0.80 |
| word_assoc | `-d -C` | 0.372 | 1.02 | 0.96 | 0.88 | 0.84 |
| air30k | `-C` | 0.527 | 1.10 | 1.03 | **0.85** | 0.92 |
| malaria | `-C` | 0.487 | 0.99 | 1.03 | 0.91 | **0.62** |
| om5_N256_E100k | `-C -d` | 1.045 | 1.03 | 1.01 | **0.98** | 1.22 |
| web-NotreDame | `-d -C -2` | 2.962 | 1.03 | 0.91 | 0.61 | 0.63 |
| web-NotreDame | `-d -C` | 2.941 | 1.08 | 1.07 | **1.02** | 1.46 |

- *On eight threads* batches are clearly faster on malaria only, about as fast on word_assoc `-d -C` and
  web-NotreDame `-d -C -2`, and slower on the other four, by almost half on web-NotreDame `-d -C`.
- *The batches columns are a little flattered:* the experiment's build takes 0.92 to 1.02 times the merged
  build's time when batches are switched off.
- *A busy machine turns the result around.* The same comparison with a load average of 40 to 140 on the ten
  cores gave 1.52 for malaria's batches and made them slower on every row but air30k: many short parallel
  regions wait for the slowest thread more often than few long ones.
- *By CPU time* more of the loop could run in parallel with batches (on malaria 90% against 20%, on
  word_assoc `-d -C -2` 89% against 75%), so many idle cores may look better than this table.

**What it means for a GPU.** A device-only search is out: the column that a GPU needs is the one that loses
1% to 145% on half of the rows. With the small levels kept on the CPU, a batch is n/64 units, about 170 on word_assoc and 5 000
on web-NotreDame, and a trial on word_assoc has about a thousand of them. With batches that
small, eight threads are slower than settling one at a time on four of the seven rows above, and slower than
one thread on two of them. Starting a GPU kernel costs more than starting a parallel region. The published
comparison agrees: a Louvain search on an NVIDIA A100 "performs only on par with" the same author's multicore
one (arXiv 2501.19004), for want of parallel work in the later passes. Apple GPUs also have no double
precision.

**Left open.** web-NotreDame `-d -C` gains nothing from the flag at eight threads. Its hierarchy is some
21 000 small searches, run one after another, and each is independent of the others.

### F91 — Master sync through 2.16.1 and #1597: what the merge broke without a conflict, and which of master's bugs the columnar engine had too (2026-12-25)

144 master commits (`d1cf77ec..ff2981c9`), merged on tip `2b8760ea`. Eight files conflicted. The three problems
that would have changed results came from places that merged cleanly.

**What merged cleanly and was wrong:**
- **Single-trial `-C` runs lost every pass after the trial** (deep repair, the two-level rescue, the dissolve of
  unprofitable levels). `maybeDeepRepairBest` read "one trial" from placeholder rows in `result.bestTree`. Master
  stopped creating those rows, so the function saw an empty tree and returned. ninetriangles `-C -N1`: 3.3858
  instead of 3.3719 bits. An empty `bestTree` now means what it says: no trial was recorded, the tree in memory is
  the winner. The `columnar-contract` tests found it. A probe that compared the codelengths in `--timing-json`'s
  `trials` did not, since a trial's codelength is taken before these passes. Read the final codelength.
- **A node's teleport weight has its own field** (#1572: `teleportWeight`, before that `weight`). The columnar leaf
  level still copied `weight`, which compiles and is another number.
- **An array of values per link no longer covers every link.** Master keeps the links it simulates between layers in
  factored form, outside the link list (#1532). The branch's `m_codedLinkFlows` had one value per listed link.

**The Markov-scaled link flow is computed, not stored.** A link's coded flow is its flow times the Markov time of its
source, or under undirected flow the smaller of its two ends' times. `StateNetwork` keeps one time per node and
`codedLinkFlow` does the multiplication, where it kept 8 bytes per link and had to clear them at every rebuild of the
link list. `forEachCodedLink` walks the listed and the factored links alike, and the enter and exit flow of every
flow model come from one loop over it.

**A bug this uncovered on the branch tip:** `-d --variable-markov-time` on a network with dangling nodes used the
wrong node's flow. The directed flow is worked out with the dangling nodes in a block of their own, and the local
scale read the flow by the node's place in the network instead of its place in the flow. The same partition, scored
by both:

| network | flags | tip `2b8760ea` | now, and master's OO |
|---|---|--:|--:|
| ninetriangles | `-d --variable-markov-time` | 3.6777 | 3.5946 |
| jazz | `-d --variable-markov-time` | 6.6080 | 6.2774 |
| jazz | `-d --to-nodes --variable-markov-time` | 6.4842 | 5.8909 |

No benchmark row uses the option, so no snapshot number was affected. The new test scores one partition with the
node ids in two orders.

**How it was checked:** 594 cases (11 example and fixture networks, 54 flag sets over flow model, teleportation,
Markov time, regularization, entropy correction and multilayer relaxation). Master's OO partition is scored by
master, by the merge's OO engine and by its `-C`. All three agree on every case except `--entropy-corrected` on state
input (10 cases), where the columnar engine applies the correction and the OO engine says that it does not.

**Master's fixes, checked against the columnar engine:**
- **Had the bug, fixed here in its own form:**
  - *Single-node modules above one module* (#1336). The one-module fallback skipped a partition of single-node
    modules. Master's fix covers metadata runs. The columnar one covers every run, since it is not only metadata:
    a bipartite fixture `-d --to-nodes` ended at 1.585 against 1.333 bits for one module, and two unlinked nodes under
    `-d --recorded-teleportation --to-nodes --use-node-weights-as-flow` at 1.877 against 1. Such modules often tie
    with one module up to rounding, so they lose only past the search's improvement threshold.
  - *Exceptions inside a parallel region* (#1498–#1500). Running out of memory while `--inner-parallelization`
    prices moves ahead ended the process. The exception now reaches the caller.
- **Did not have it:** #1485 (ragged start tree under `-2`), #1518 (index codelength below 0), #1519 (one-node
  network), #1549 (start modules frozen after the first pass), #1552 (search ends at one module too early), #1559
  (stale list of empty modules), #1429 (`-F` from a seeded tree), #1593 (forked process), #1572 (a run that changes
  the next one).
- **Shared code, so fixed by the merge:** #1479, #1487, #1488, #1553, #1600 in the flow.

**Master's Python suite with `--columnar` on every run** (a throwaway build): 4,707 pass, 33 fail. Nine tests ask for
the OO engine's own warnings or start a process that cannot see the switch. The other 24 fail on the tip in the same
way:
- 19 are `test_multilevel_codes_no_worse_than_two_level_with_the_same_seed`: a `-C -N1` run can end above
  `-C -2 -N1` on small networks (unbalanced_hierarchy `-d`, seed 1: 3.5097 against 3.3390 bits). #1539 is the same
  comparison on planted networks.
- A path of 300 nodes started from a tree 300 levels deep takes more than 60 s. The time grows with about the third
  power of the depth (0.06 s at 60 levels, 0.6 s at 120).
- A hard start partition with `--entropy-corrected` on multilayer input reports 3 bits, and its tree reads back as
  3.0602.
- Two compare `--entropy-corrected` on state and metadata input with a reference that leaves the correction out, as
  the OO engine does there. One expects isolated nodes to share modules under `--regularized`.

**C++14 (#1422).** `if constexpr`, `[[maybe_unused]]` and a structured binding kept the branch from building as C++14,
which master requires since #1404. They are gone, and the compiler still removes the branches that `if constexpr`
decided.

**Where the time went.** The columnar search does the same work as before. What got cheaper is everything before it:
reading the file, building the network and calculating the flow. `--no-infomap` runs exactly that part, so the two
binaries can be compared with and without the search (instructions, minimum of 2):

| network | read, flow, score | whole `-C -N1` run | saved before the search, of all saved |
|---|--:|--:|--:|
| malaria | 1.917G → 0.768G (−60%) | 4.436G → 3.285G (−26%) | 1.150G of 1.151G |
| web-NotreDame | 7.196G → 4.924G (−32%) | 23.760G → 21.447G (−10%) | 2.272G of 2.312G |
| air30k `-d --regularized` | 2.832G → 1.991G (−30%) | 5.606G → 4.767G (−15%) | 0.841G of 0.838G |
| air30k | 0.863G → 0.597G (−31%) | 4.069G → 3.800G (−7%) | 0.266G of 0.269G |
| powergrid | 0.134G → 0.114G (−15%) | 0.405G → 0.384G (−5%) | 0.021G of 0.022G |
| word_assoc | 1.102G → 0.702G (−36%) | 3.634G → 3.036G (−16%) | 0.400G of 0.598G |

That is one cost per run and not per trial, so it shows most at `-N1` (−5.1% summed) and least at `-N10` (−2.5%). What
else got cheaper on word_assoc was not traced.

**OO caught up in cost.** Master's other speed-ups are in the OO engine's search, which `-C` does not run: −37% in
instructions summed over the 28 OO rows, against −3.0% over the 332 columnar ones. Columnar still ends shorter in bits
on the large networks, but on four rows it now takes more instructions than OO: air30k `-2 -N10` +85% (+13% before
this sync), air30k `--regularized` `-2` +24% (−16%), word_assoc with preferred modules +20% (−23%) and wikispeedia
`-2d` +6% (−27%). Which of master's changes to the OO search (#1597, #1598, #1601, #1604, #1606, #1607 among them) have
a columnar counterpart worth building was not looked at.

**Why a few codelengths move.** The node flows differ in the last digits: at most 3e-13 relative (om8 `-d`), 3e-15 on
air30k, 6e-16 on om2. Master sums the flow in another order in several places (#1553 and #1600 among them; which one
moves which network was not separated). Two moves that were equally good can then swap, and the search takes another
path. The score itself did not change: for every row that moved, one partition gets
the same codelength from both binaries to 3e-15 (OO malaria to 1e-12). Over 20 seeds with `-N1` no mean change is larger than its
standard error (om2 `-2d` −0.004 ± 0.016%, om7 `-d` +0.002 ± 0.009%).

The same rounding decides a tie in the OO engine. CI compares 62 small cases with the last release on Linux, and
modular_wd.net with `-d --recorded-teleportation` ended with node 1 in the module of nodes 14 to 17 instead of on its
own. Both partitions score 3.49593488511932 bits in both binaries, and master returns either one, depending on the
seed (27 and 127 of 300). It is listed as a known difference.

**A rule check that no sync could pass.** `scripts/check_agent_rules.py` looks at the lines and commits a pull request
adds. On a sync those include everything from master, and it reported 37 of master's own lines. The CI job that all
other jobs wait for runs it. It now leaves out what is already on `origin/master`.

**F91 addendum — three more master commits (`ff2981c9..d7cd6b9c`), merged the same day before landing:**
- **#1557 makes the links of a multilayer leaf node on demand** where master kept them stored. A reader of
  `InfoNode::outEdges()` compiles and finds no links. The columnar search is not affected, since
  `buildColumnarLeafInput` reads the network. `--columnar-check` and `--columnar-two-level` build from the leaf
  nodes, so those runs keep the stored links. A test compares both, and four `-C` searches, with the listed links.
- **`--multilayer-layerwise-start`** is a phase of the OO search. With `-C` it warns that it has no effect.
- **#1329, the flow of `-d --bipartite-teleportation`,** is shared code. Where features have no links back, both
  engines now report master's codelength for the same partition (a made-up network of 24 + 12 nodes: 3.9626, before
  3.9632 bits).
- **#1613** is this branch's own fix of the rule check, already on master word for word.
- **Checked** with 915 cases (15 networks, 61 flag sets): master, the merge's OO engine and its `-C` score master's
  partition equally, except `--entropy-corrected` on state input, as above.

### F92 — The dissolve pass was quadratic in the number of sibling modules (2026-12-25)

`dissolveUnprofitableLevels` priced every sibling again after each dissolve, and took the dissolved module
out of its parent's child list by reading the whole list. With 100 000 top modules that is the square of
100 000. Under `--entropy-corrected` every removed codebook has a gain of its own, so many modules dissolve,
and on 7 of 393 networks from netzschleuder a trial of a few seconds was followed by a pass that did not end
within 100 s. The OO pass had the same cost (#1606), and has a bound for it that the columnar one lacked.

A dissolve can only lower the gain of its siblings. A gain reads the parent through its codeword use `u`
alone, as `plogp(u) − plogp(u + d)`, where `d ≥ 0` is what the module's children enter beyond what the module
does. The difference falls as `u` grows, and a dissolve makes `u` grow. So a gain in the queue is an upper
bound, and a sibling is priced again only when it comes first. Only the parent and the lifted modules, whose
gains can go up, are priced at once. Dissolved children stay in the child list, marked.

CPU time of the whole run, `-C --entropy-corrected -N1`, seed 1, one thread. Before is `2b8760ea` for the first
two rows and the sync in #1611, where the pass is the same, for the others:

| network | flags | before | now | bits |
|---|---|--:|--:|--:|
| arxiv_authors | | stopped at 1 084 s | 3.3 s | 10.2770068 |
| gleif_ownership | `-d` | 136 s | 3.5 s | 1.114348331, the same |
| dbpedia_occupation | | 100 s | 3.8 s | 7.138010181, the same |
| chicago_police_complaints | | over 99 s | 6.7 s | 8.564645402 |
| stackexchange_threads | | over 99 s | 7.2 s | 6.913953385 |
| latvia_company_ownership | `-d` | over 99 s | 8.4 s | 1.720643112 |
| estonia_company_ownership | `-d` | over 97 s | 16.1 s | 1.879283024 |

The order of the dissolves is the same but for ties, which now go to the lower module id. On 363 networks in 8
configurations (`-C -N1`, seed 1) all 2 904 codelengths are the same to the ten digits printed, and 2 890
trees. The other 14 are ties.

### F93 — State and multilayer networks: the same search with fewer logarithms, probes and hash maps (2026-12-26)

On `multi.net` (five layers, 49 999 state nodes) `-C` was slower than the OO engine, where it wins on other large
networks. A profile put the time in the memory correction and in the merge pass, not in the search as such. None of
the changes below adds, removes or reorders a move or a merge.

- **Candidates of a visit are priced together.** `MemCorrection::moveDeltas` walks the states of the node's physical
  node (leaf pass) or the table of each physical node of the unit (module passes) once, and spreads the flow over
  the candidates. Before, each candidate looked up each physical node. With few candidates the lookups are kept.
- **A bound turns down most candidates.** The correction is exact, and the base change has a lower bound without
  logarithms (`deltaCodelengthLowerBound`, the bound of #1619). The candidate with the lowest bound is priced
  first, then only those whose bound is not above the best change so far.
- **The two up-builds share their start.** Both strategies built the bottom level and ran the first pass over it,
  with the same result. Now it is done once.
- **`mergeLeafModulesWithinParents`** kept a hash map of neighbours per module and priced every pair in every
  round. Now it holds a list of the neighbours under the same parent, prices a module again only when its
  neighbourhood changed, and drops a pair whose bound (log-sum inequality) shows no gain.
- **`setUnits` and `initMoveLoop`** build their aggregates by going through the physical nodes in order, without hash maps.
- Links and module data of the visits ahead are prefetched (as #1617 does for the OO engine).

What did not help: fewer sweeps in the first pass (1, 2, 3 or 5 instead of 10) gave longer codes and no less time.

An open question this did not touch: with `-N1` the default search never starts from the two-level partition (F59),
and on most of the multilayer networks below its code is longer than the OO engine's, by up to 26 %. With
`--two-level` in both, `-C` is as good as the OO engine or better on all of them, but still the slower of the two on
most of the made-up ones.

Wall time of the whole process, `-N1`, one thread, mean over seeds 1–3, runs interleaved. OO is master `ef011fb6`,
before is `b25d9d0c`. The `ml_` networks are made up (planted groups, 2 to 30 layers); `multi` is a
multilayer network with five layers, `astro2` a state network built on ca-AstroPh.

Default search:

| network | OO (s) | `-C` before (s) | `-C` now (s) | OO (bits) | `-C`, both (bits) | peak MB, OO / before / now |
|---|--:|--:|--:|--:|--:|--:|
| ml_10layers | 1.50 | 4.80 | 1.59 | 8.0043 | 10.0660 | 85 / 306 / 259 |
| ml_2layers | 1.58 | 1.95 | 1.29 | 8.1200 | 8.1974 | 79 / 113 / 109 |
| ml_30layers | 3.47 | 6.14 | 1.91 | 8.9525 | 8.5779 | 96 / 246 / 209 |
| ml_50k | 3.42 | 5.18 | 2.26 | 11.0074 | 11.1841 | 109 / 221 / 169 |
| ml_differs | 0.81 | 1.73 | 0.74 | 8.9066 | 9.3481 | 51 / 173 / 157 |
| ml_noise | 0.52 | 1.98 | 0.70 | 11.5242 | 10.9701 | 41 / 150 / 128 |
| ml_partly | 0.60 | 0.78 | 0.41 | 8.5060 | 8.5536 | 32 / 57 / 52 |
| ml_small | 0.03 | 0.04 | 0.03 | 6.2106 | 6.5382 | 9 / 17 / 17 |
| multi | 3.03 | 4.54 | 2.71 | 9.6148 | 9.7198 | 160 / 247 / 247 |
| astro2 | 2.88 | 1.78 | 1.28 | 6.4106 | 6.4707 | 81 / 146 / 137 |

`--two-level`:

| network | OO (s) | `-C` before (s) | `-C` now (s) | OO (bits) | `-C`, both (bits) | peak MB, OO / before / now |
|---|--:|--:|--:|--:|--:|--:|
| ml_10layers | 1.23 | 3.54 | 1.90 | 8.0043 | 8.0030 | 85 / 169 / 156 |
| ml_2layers | 1.15 | 2.23 | 1.25 | 8.1200 | 8.1199 | 80 / 231 / 226 |
| ml_30layers | 2.52 | 10.24 | 3.28 | 9.4042 | 9.0737 | 96 / 244 / 201 |
| ml_50k | 2.25 | 10.47 | 3.38 | 11.5580 | 11.4986 | 101 / 202 / 182 |
| ml_differs | 0.60 | 1.79 | 0.80 | 8.9703 | 8.9694 | 51 / 137 / 81 |
| ml_noise | 0.51 | 3.95 | 1.29 | 11.5242 | 11.5242 | 41 / 113 / 90 |
| ml_partly | 0.31 | 1.66 | 0.71 | 9.2163 | 9.2023 | 30 / 143 / 132 |
| ml_small | 0.02 | 0.05 | 0.04 | 6.2106 | 6.2106 | 9 / 22 / 22 |
| multi | 2.78 | 4.65 | 2.41 | 9.6148 | 9.6148 | 161 / 186 / 178 |
| astro2 | 2.04 | 2.26 | 1.24 | 6.5369 | 6.4669 | 80 / 152 / 140 |

On 393 networks from netzschleuder in 8 configurations (`-C -N1`, seed 1) all 3 144 codelengths and trees are the same
as before. So are those of the four example state and multilayer networks and the `ml_` networks in 7 configurations
(`-N2`, seed 3). The performance snapshot was not measured again.
