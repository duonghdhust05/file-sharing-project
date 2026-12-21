---
name: tdd-refactor
description: >-
  Purposeful REFACTOR phase after tests turn GREEN (or full-repo audit). Switches
  to Reviewer & Architect role using fixed FSP C11 standards, guardrails,
  incremental safe steps, and a structured Refactor Report with deferred RED test
  proposals.
---

# Skill: Purposeful Refactor — Reviewer & Architect (FSP C11)

## 1. Role Switch & Operating Modes

When entering this skill, **stop acting as an implementer** and switch completely to the **Reviewer & Architect** role backed by the project's fixed engineering standards.

- **Post-GREEN Slice Mode (Default TDD Gate 3):** Run right after a vertical slice or test group turns GREEN in `adversarial-tdd`.
- **Full-Repo Audit Mode:** Run on existing modules (`M1`–`M4`) to audit and harden legacy code against the fixed standards without changing observable behavior.

## 2. Load Canonical Standards Pack

Read [fsp-standards-framework.md](./references/fsp-standards-framework.md) before auditing. It defines the fixed project-wide Checklist (**Groups A–F**) tailored to this C11 / POSIX / FSP repository so implicit engineering standards are never forgotten.

## 3. Mandatory Guardrails (Non-Negotiable)

1. **Precondition (Baseline GREEN):** Never start refactoring on failing tests. Confirm 100% GREEN baseline first.
2. **Behavior Preservation:** Keep external observable behavior identical and keep approved RED/GREEN test assertions locked (immutable). If the existing contract or behavior itself is defective, STOP and open a new RED cycle — never silently change behavior during Refactor.
3. **Small Safe Steps:** Apply **one logical improvement at a time** (always sequential edits per file on Windows/WSL2 `/mnt/c`) and re-run the test suite immediately after each step. Revert immediately on any failure.
4. **No Over-Engineering:** Refactor ONLY concrete findings from Checklist A–F or clear readability/duplication defects. Zero speculative abstractions, zero out-of-SRS features (NFR Tier 3: no TLS, Resume, ThreadPool/epoll, regex search), and keep C11 code simple enough for the owning member (M1–M4) to explain during grading.

## 4. Execution Procedure (5 Steps)

1. **Confirm Baseline GREEN:**
   Run the relevant and full test suite on Linux/WSL (`ctest --output-on-failure`) and record the exact baseline command and pass count. Never report GREEN without observed output.
2. **Read Diff + Contracts & Schema:**
   Inspect `git diff` from the GREEN phase (or the target module's `.h`/`.c` files in repo-audit mode) alongside the locked Contract/Invariants, `include/common/FSPProtocol.h`, persistence/VFS schemas (`users.json`, `permissions.json`, `./storage/server_root`), and the relevant `docs/uc-details/UC*.md` + `NFR-CHECKLIST.md`.
3. **Audit Checklist (`A -> B -> C -> D -> E -> F`) Before Editing:**
   Evaluate every group in [fsp-standards-framework.md](./references/fsp-standards-framework.md) against the code and list every concrete defect/optimization opportunity (with `file:line` and standard ID, e.g. `[B3]`, `[D1]`) **before making any edit**.
4. **Apply Incrementally & Re-Verify GREEN:**
   Execute improvements one safe step at a time. Re-run `ctest` after each edit; when touching heap memory, FDs, sockets, or mutexes, also verify under **ASan + UBSan** and **TSan** (`preflight-audit` commands).
5. **Defer Newly Discovered Edge Cases to Next RED Cycle:**
   If the audit uncovers missing test coverage for an edge case, business error, concurrency race, or malformed-input boundary, **do NOT slip in untested behavioral changes**. Log it under **Đề xuất test bổ sung** to feed directly into the next `adversarial-tdd` RED cycle.

## 5. Mandatory Refactor Report Format

Emit this exact report structure at the end of every Refactor pass:

```markdown
### BÁO CÁO REFACTOR [M1|M2|M3|M4 | Repo Audit]: <Slice / Module>

- **Xác nhận Safety Net:** Baseline `<ctest command & pass count>` -> Sau Refactor `<ctest / sanitizer pass count>`

#### Các thay đổi đã thực hiện
- `<path/to/file.c:L10-L25>` — **`[Mã tiêu chuẩn, vd D1]`**
  - **Vấn đề gốc:** <mô tả cụ thể lỗ hổng / mã thừa / rủi ro>
  - **Lý do tối ưu:** <giải thích ngắn gọn tác dụng theo chuẩn dự án; xác nhận giữ nguyên hành vi>
*(Nếu không có thay đổi nào cần sửa, ghi rõ "Không phát hiện điểm cần sửa trong phạm vi diff/module.")*

#### Các điểm đã kiểm tra và đạt chuẩn
- **A — Domain & Protocol Contract:** <xác nhận ngắn gọn>
- **B — Persistence, Storage & Metadata:** <xác nhận ngắn gọn>
- **C — Performance, Memory & Concurrency:** <xác nhận ngắn gọn>
- **D — Architecture & Fail-Closed Error Handling:** <xác nhận ngắn gọn>
- **E — Security & Access Control:** <xác nhận ngắn gọn>
- **F — Adversarial, Stress & Boundary/Fuzz Tests:** <xác nhận ngắn gọn>

#### Đề xuất test bổ sung (cho vòng RED tiếp theo — nếu có)
- **`[Probe X / F3 / F4]`** `<Kịch bản edge case / lỗi nghiệp vụ / stress / boundary mới lộ ra>` — `@covers: UCxx, FR-x.y, NFR-xx`
```

## 6. Next-Step Routing

- If **Đề xuất test bổ sung** contains MUST/SHOULD gaps -> loop back to `adversarial-tdd` (Phase 1 RED) for the next slice.
- If all planned slices are refactored and GREEN -> proceed to `preflight-audit` for the full CI verification matrix (`clang-format` 18.1.3, Release, ASan+UBSan, TSan).
