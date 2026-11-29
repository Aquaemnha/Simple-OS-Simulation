# BÁO CÁO BÀI TẬP LỚN HỆ ĐIỀU HÀNH

> **Môn học:** CO2018 – Nguyên lý Hệ điều hành
>
> **Học kỳ:** HK261
>
> **Trường:** Đại học Bách khoa TP.HCM (HCMUT) – ĐHQG-HCM
>
> **Đề bài:** Simple OS Simulation – demacOprx release
>
> **Ngôn ngữ:** C (GNU C11), C++ (GNU++17) cho phần Verilator
>
> **Coding style:** GNU coding style (Section 3.1 đề bài)

---

## Danh sách thành viên

Mã nhóm ____________________

| STT | MSSV | Họ và tên | Nhiệm vụ chính |
|-----|------|-----------|-----------------|
| 1 |  |  | Scheduler – MLQ |
| 2 |  |  | Virtual Memory – User/Kernel Space, VMA |
| 3 |  |  | Physical Memory – MM64 5-level Paging |
| 4 |  |  | DMA Co-processor – Verilator RTL |
| 5 |  |  | Synchronization, Tích hợp & Kiểm thử toàn hệ thống |

---

## Mục lục

1. [Tổng quan kiến trúc hệ thống](#1-tổng-quan-kiến-trúc-hệ-thống)
2. [Cấu hình hệ thống và định dạng đầu vào](#2-cấu-hình-hệ-thống-và-định-dạng-đầu-vào)
3. [Module Scheduler – Multi-Level Queue](#3-module-scheduler--multi-level-queue)
4. [Module Memory Management – MM64 5-Level Paging](#4-module-memory-management--mm64-5-level-paging)
5. [Module DMA Co-processor – Cơ chế bất đồng bộ](#5-module-dma-co-processor--cơ-chế-bất-đồng-bộ)
6. [Module Synchronization – Đồng bộ hóa tài nguyên](#6-module-synchronization--đồng-bộ-hóa-tài-nguyên)
7. [Kết quả kiểm thử](#7-kết-quả-kiểm-thử)
8. [Lệnh chạy demo](#8-lệnh-chạy-demo)
9. [Trả lời câu hỏi đề bài](#9-trả-lời-câu-hỏi-đề-bài)
10. [Tài liệu đối chiếu](#10-tài-liệu-đối-chiếu)

---

## 1. Tổng quan kiến trúc hệ thống

### 1.1 Mô tả chung

Simple OS mô phỏng một hệ điều hành đa CPU trên user-space Linux, bao gồm:

- **Scheduler** dùng Multi-Level Queue (MLQ) với 140 mức ưu tiên.
- **Memory Manager** dùng bảng phân trang 5 cấp 64-bit (PGD → P4D → PUD → PMD → PT) và chia vùng user theo kích thước.
- **DMA Co-processor** chạy trên mô hình phần cứng Verilator RTL, tương tác bất đồng bộ với CPU qua interrupt.
- **System Bus** (`sysbus`) làm trung gian truy cập RAM giữa CPU và DMA.
- **Timer** đồng bộ các CPU và loader theo time slot.
- **Syscall table** xử lý các system call liên quan đến bộ nhớ và DMA.

### 1.2 Luồng chạy của mô phỏng

```text
input/ → main → loader → hàng đợi MLQ → CPU
CPU → syscall bộ nhớ → tra PID → MMU → RAM
CPU → syscall DMA → MMU lấy địa chỉ bus → DMA worker → model Verilator → RAM
                  CPU nhận kết quả ← SIGUSR1 ← worker ← ch_done
```

`main()` cài handler `SIGUSR1`, đọc cấu hình rồi khởi tạo RAM, SWAP,
bảng trang kernel và DMA. Loader đưa tiến trình vào MLQ khi đến slot
đã định. Các CPU lấy tiến trình từ MLQ, thực thi lệnh và chờ slot kế
tiếp qua timer. Sau khi các luồng CPU và loader kết thúc, `main()` dừng
DMA và thu hồi tài nguyên.

---

## 2. Cấu hình hệ thống và định dạng đầu vào

### 2.1 File cấu hình OS (`input/<tên>`)

```
<time_slice> <số_CPU> <số_process>
<RAM_SIZE> <SWAP0> <SWAP1> <SWAP2> <SWAP3>
<thời_điểm_1> <tên_process_1> <priority_1>
<thời_điểm_2> <tên_process_2> <priority_2>
...
```

Cấu hình kiểu cũ như `sched_0` bỏ dòng RAM/SWAP và dùng RAM 4 MiB. Ví dụ ở tr. 21 của đề cho phép dùng địa chỉ kernel cố định. Bản này đặt `MM64_KERNEL_BASE` trong `include/mm64.h`.

**Ví dụ file `input/os_dma`:**

```
4 2 1
4194304 0 0 0 0
0 dma 70
```

Giải thích:
- `time_slice=4`: Mỗi lần CPU dispatch, process được chạy tối đa 4 instruction.
- `2` CPU threads, `1` process.
- RAM = 4,194,304 bytes = 4 MiB. Không dùng swap (tất cả = 0).
- Process `dma` (file `input/proc/dma`) được nạp tại time slot 0 với priority 70.

**Ví dụ file `input/os_1_singleCPU_mlq_paging`:**

```
2 1 8
1048576 16777216 0 0 0
1 s3  3
3 m0s 3
4 s4  4
5 s2  3
7 p1s 2
9 s0  1
11 m1s 2
16 s1  0
```

Giải thích:
- `time_slice=2`, 1 CPU, 8 processes.
- RAM = 1 MiB, SWAP0 = 16 MiB.
- 8 process với priority từ 0 (cao nhất) đến 4, nạp lần lượt tại các time slot 1, 3, 4, 5, 7, 9, 11, 16.

### 2.2 File chương trình process (`input/proc/<tên>`)

```
<priority_mặc_định> <số_instruction>
<instruction_1>
<instruction_2>
...
```

Mỗi instruction có dạng: `<opcode> [arg0] [arg1] [arg2] [arg3]`

**Bảng instruction set đầy đủ:**

| Opcode | Số arg | Ý nghĩa | Ví dụ |
|--------|--------|---------|-------|
| `calc` | 0 | Mô phỏng một lệnh tính toán | `calc` |
| `alloc` | 2 | Cấp phát `arg0` bytes vào symbol register `arg1`. VMA được chọn theo kích thước | `alloc 8192 0` |
| `free` | 1 | Giải phóng vùng nhớ tại symbol `arg0` | `free 0` |
| `read` | 3 | Đọc 1 byte từ region `arg0` offset `arg1`, lưu vào register `arg2` | `read 4 0 9` |
| `write` | 3 | Ghi byte `arg0` vào region `arg1` offset `arg2` | `write 42 4 0` |
| `kmalloc` | 2 | Cấp phát `arg0` bytes trong kernel space, gán vào symbol `arg1`. Vùng vật lý liên tục (contiguous) | `kmalloc 8192 2` |
| `copy_from_user` | 4 | Sao chép từ user region `arg0` sang kernel region `arg1`, offset `arg2`, length `arg3` | `copy_from_user 0 2 0 8192` |
| `copy_to_user` | 4 | Sao chép từ kernel region `arg0` sang user region `arg1`, offset `arg2`, length `arg3` | `copy_to_user 3 1 0 8192` |
| `dma_memcpy` | 4 | Yêu cầu DMA truyền dữ liệu: source region `arg0`, dest region `arg1`, offset `arg2`, length `arg3` | `dma_memcpy 2 3 3 4100` |
| `syscall` | 1–4 | Gọi syscall số `arg0` | `syscall 440 1` |

**Ví dụ file `input/proc/dma` (27 instruction):**

```
70 27
alloc 8192 0          ← Cấp 8KB user space → VMA 2 (Large, >4096B), symbol 0
alloc 8192 1          ← Cấp 8KB user space → VMA 2, symbol 1
kmalloc 8192 2        ← Cấp 8KB kernel space (contiguous), symbol 2
kmalloc 8192 3        ← Cấp 8KB kernel space, symbol 3
alloc 16 4            ← Cấp 16B user space → VMA 0 (Small, ≤1024B), symbol 4
write 201 0 2         ← Ghi 201 vào region 0, offset 2
write 129 0 3         ← Ghi 129 vào region 0, offset 3
...
copy_from_user 0 2 0 8192  ← Sao chép 8KB từ user(0) → kernel(2)
dma_memcpy 2 3 3 4100      ← DMA truyền 4100B từ kernel(2) → kernel(3), offset 3
write 42 4 0               ← CPU tiếp tục ghi trong lúc DMA chạy
read 4 0 9                 ← CPU tiếp tục đọc trong lúc DMA chạy
...
copy_to_user 3 1 0 8192    ← Sao chép 8KB từ kernel(3) → user(1)
read 1 2 9                 ← Đọc lại dữ liệu đã truyền qua DMA
...
free 0
free 1
free 2
free 3
```

### 2.3 Compile-time configuration (`include/os-cfg.h`)

```c
#define MLQ_SCHED 1          /* Bật Multi-Level Queue scheduler */
#define MAX_PRIO 140         /* 140 mức ưu tiên (0..139) */
#define MM_PAGING            /* Bật paging memory management */
/* #define MM_FIXED_MEMSZ */  /* Tắt – dùng dynamic allocation */
#define IODUMP 1             /* In READ output ra stdout */
#define PAGETBL_DUMP 1       /* In thống kê page table khi process kết thúc */
#define MM64 1               /* Bật chế độ địa chỉ 64-bit (5-level paging) */
```

**Các hằng số quan trọng khác:**

| Hằng số | File | Giá trị | Ý nghĩa |
|---------|------|---------|---------|
| `MAX_PRIO` | `sched.h` | 140 | Số mức ưu tiên MLQ |
| `MAX_QUEUE_SIZE` | `queue.h` | 50 | Tối đa 50 process trong mỗi hàng đợi |
| `PAGING64_PAGESZ` | `mm64.h` | 4096 | Page size = 4 KiB |
| `PAGING64_CPU_BUS_WIDTH` | `mm64.h` | 57 | Bus 57-bit |
| `TABLE_ENTRIES` | `mm64.c` | 512 | Mỗi bảng phân trang 512 entry |
| `PAGING_PTE_FPN_MASK` | `mm.h` | bit [0:15] | 16-bit FPN → max 65,536 frames (256 MiB) |
| `MM64_KERNEL_BASE` | `mm64.h` | `0xffff800000000000` | Ranh giới kernel space |
| `MM64_USER_LIMIT` | `mm64.h` | `1 << 56` | Giới hạn user space |
| `PAGING_MAX_MMSWP` | `os-mm.h` | 4 | Tối đa 4 swap device |
| `PAGING_MAX_SYMTBL_SZ` | `os-mm.h` | 30 | Tối đa 30 symbol (region) mỗi process |

---

## 3. Module Scheduler – Multi-Level Queue

### 3.1 Cấu trúc dữ liệu

**File:** `src/sched.c`, `include/sched.h`, `include/queue.h`

```c
/* queue.h */
#define MAX_QUEUE_SIZE 50
struct queue_t {
    struct pcb_t *proc[MAX_QUEUE_SIZE];  /* Mảng con trỏ PCB */
    int size;                            /* Số phần tử hiện tại */
};

/* sched.c – biến static */
static struct queue_t mlq_ready_queue[MAX_PRIO];  /* 140 hàng đợi ưu tiên */
static struct queue_t running_list;                /* Process đang chạy */
static pthread_mutex_t queue_lock;                 /* Mutex bảo vệ truy cập */
static unsigned int priority;                      /* Con trỏ hàng đợi hiện tại */
static unsigned int remaining;                     /* Số slot còn lại trước khi chuyển queue */
```

Mỗi `queue_t` là mảng cố định 50 phần tử, `dequeue()` lấy từ đầu, `enqueue()` thêm vào cuối → **FIFO** trong cùng mức priority.

### 3.2 Chính sách lập lịch chi tiết

**Cơ chế cấp time slot theo đề bài (Section 2.1):**

```
slot = MAX_PRIO - priority
```

- Priority 0 (cao nhất) → 140 slot trước khi chuyển sang queue kế.
- Priority 70 → 70 slot.
- Priority 139 (thấp nhất) → 1 slot.

**Thuật toán `get_proc()`:**

```
1. Lock queue_lock
2. Bắt đầu từ priority hiện tại (biến `priority`)
3. Duyệt tối đa MAX_PRIO lần:
   a. Nếu mlq_ready_queue[priority] không rỗng VÀ running_list chưa đầy:
      - Dequeue process từ mlq_ready_queue[priority]
      - Enqueue vào running_list
      - Giảm remaining (slot còn lại cho queue này)
      - Nếu remaining > 0 → break (trả process)
   b. Chuyển sang queue kế: priority = (priority + 1) % MAX_PRIO
   c. Reset remaining = MAX_PRIO - priority
   d. Nếu đã lấy được process → break
4. Unlock queue_lock
5. Trả về process (hoặc NULL nếu không có)
```

Mỗi đơn vị quota là một lần lấy tiến trình khỏi hàng. Scheduler giữ vị trí qua các lần gọi `get_proc()` và đi tiếp khi hàng rỗng hoặc hết quota. Trong cùng hàng, tiến trình chạy theo round-robin với time slice của cấu hình.

### 3.3 Các hàm queue cơ bản (`queue.c`)

| Hàm | Hiện thực |
|-----|-----------|
| `enqueue(q, proc)` | Thêm process vào cuối mảng `q->proc[]`. Trả `-ENOSPC` nếu đầy (50 phần tử). |
| `dequeue(q)` | Lấy process ở index 0, `memmove()` dịch toàn bộ mảng sang trái 1 vị trí. |
| `purgequeue(q, proc)` | Tìm process trong mảng, xóa và dịch các phần tử phía sau. Dùng khi requeue hoặc finish. |
| `empty(q)` | Kiểm tra `q->size == 0`. |

### 3.4 Luồng vòng đời process trong scheduler

```mermaid
flowchart LR
    LOAD["Loader\nadd_proc()"] --> READY["mlq_ready_queue[prio]\n(hàng đợi ready)"]
    READY --> |"get_proc()"| RUNNING["running_list\n(đang chạy trên CPU)"]
    RUNNING --> |"put_proc()\n(hết time_slice\nhoặc DMA busy)"| READY
    RUNNING --> |"finish_proc()\n(thực thi xong)"| DONE["Giải phóng\nrelease_process()"]
```

### 3.5 Tiến trình cần kết quả DMA

Lệnh truy cập vùng đang bận được thử lại ở lần điều phối sau, giữ nguyên PC.
Tiến trình đã chạy hết lệnh vẫn giữ vùng nhớ của nó đến khi kết quả DMA được
xử lý. Trong thời gian đó, scheduler có thể cấp CPU cho tiến trình khác.

### 3.6 Gantt của `./os sched_0`

Lần chạy WSL2 ở mục 7 dùng một CPU và time slice bằng 2. Log nạp PID 1 và 2
vào hàng ưu tiên 4, PID 3 và 4 vào hàng ưu tiên 0. Khoảng `[a,b)` gồm các
slot từ `a` đến `b−1`. Số trong ô là PID chạy ở khoảng đó.

```text
CPU 0
[0,1) | [1,3) | [3,5) | [5,7) | [7,9) | [9,11) | [11,13) | [13,15)
 rảnh |   1   |   2   |   1   |   2   |    1   |    2    |    1

[15,17) | [17,19) | [19,21) | [21,23) | [23,25) | [25,27) | [27,29) | [29,30) | [30,31)
   2    |    1    |    2    |    1    |    2    |    1    |    2    |    1    |    2

[31,33) | [33,35) | [35,37) | [37,39) | [39,41) | [41,43) | [43,44) | [44,53)
   3    |    4    |    3    |    4    |    3    |    4    |    3    |    4
```

PID 4 được cấp lại CPU ở slot 46, 48, 50 và 52 khi chạy một mình. PID 3
đã được loader nạp ở slot 4. Ở slot 5 CPU vẫn chọn PID 1 vì đang đến lượt
hàng 4 và hàng này còn tiến trình lẫn quota. Tại slot 31 hàng 4 rỗng, nên
scheduler đi tiếp qua các hàng rồi quay về hàng 0. Đây là lượt đi vòng
`MAX_PRIO − priority` trong §2.1 của đề, kết hợp FIFO khi đưa tiến trình
hết time slice trở lại cuối hàng.

---

## 4. Module Memory Management – MM64 5-Level Paging

### 4.1 Tổng quan cấu trúc bộ nhớ

**Files chính:** `src/mm64.c`, `src/mm-vm.c`, `src/mm-memphy.c`, `src/libmem.c`, `src/sys_mem.c`

**Headers:** `include/mm64.h`, `include/mm.h`, `include/os-mm.h`

Hệ thống bộ nhớ gồm 3 tầng:

```
┌──────────────────────────────────────────────────────────────┐
│  Tầng 1: Syscall Layer (sys_mem.c)                           │
│  - Nhận request từ user (ALLOC, FREE, READ, WRITE, ...)     │
│  - Phân loại VMA theo kích thước                            │
│  - Gọi xuống tầng MM qua __alloc(), __free(), __read(), ... │
├──────────────────────────────────────────────────────────────┤
│  Tầng 2: Memory Manager (libmem.c + mm64.c + mm-vm.c)       │
│  - Quản lý VMA, symbol table, free region list               │
│  - Dịch địa chỉ ảo → vật lý qua 5-level page table         │
│  - Cấp phát / giải phóng frame                               │
├──────────────────────────────────────────────────────────────┤
│  Tầng 3: Physical Memory (mm-memphy.c + sysbus.c)            │
│  - Quản lý frame list (free_fp_list, used_fp_list)           │
│  - Đọc/ghi byte qua system bus (sysbus_cpu_read/write)       │
│  - Kiểm tra xung đột DMA (overlaps)                          │
└──────────────────────────────────────────────────────────────┘
```

### 4.2 Chia vùng nhớ theo kích thước

Đề §2.2.1 khuyến khích chia vùng user thành vùng nhỏ, vừa và lớn,
theo cách tổ chức trình bày trong phụ lục tr. 31. Bản này chọn mốc
1 KiB và 4 KiB. Mốc thứ hai bằng kích thước một trang MM64.

```
 User Virtual Address Space (0x0 → 0x00ffffffffffffff):
 ┌─────────────────────────────────────────────────────────────┐
 │ VMA 0 — SMALL OBJECTS (≤ 1024 bytes)                        │
 │ Base: 0x0000000100000000                                    │
 │ Dùng cho: biến nhỏ, struct, con trỏ, buffer nhỏ            │
 │ Mỗi VMA có free_region_list riêng → first-fit allocation    │
 ├─────────────────────────────────────────────────────────────┤
 │ VMA 1 — MEDIUM OBJECTS (1025–4096 bytes)                    │
 │ Base: 0x0000000200000000                                    │
 │ Dùng cho: mảng vừa, buffer 1-page                           │
 ├─────────────────────────────────────────────────────────────┤
 │ VMA 2 — LARGE OBJECTS (> 4096 bytes)                        │
 │ Base: 0x0000000400000000                                    │
 │ Dùng cho: các vùng user lớn hơn một trang                   │
 └─────────────────────────────────────────────────────────────┘

 Kernel Virtual Address Space (0xffff800000000000+):
 ┌─────────────────────────────────────────────────────────────┐
 │ Kernel VMA — CONTIGUOUS ALLOCATION                          │
 │ Dùng cho: DMA buffer (cần vật lý liên tục), kernel data    │
 │ Cấp phát qua kmalloc → mm64_map_contiguous()               │
 └─────────────────────────────────────────────────────────────┘
```

**Hiện thực trong `sys_mem.c`:**

```c
case SYSMEM_ALLOC_OP:
    status = __alloc(caller,
                     regs->a3 <= 1024   ? 0    /* VMA 0: Small  */
                     : regs->a3 <= 4096 ? 1    /* VMA 1: Medium */
                                        : 2,   /* VMA 2: Large  */
                     (int) regs->a2, regs->a3, &address);
```

**Hiện thực tạo VMA trong `init_mm()` (mm64.c):**

```c
const addr_t bases[] = { 0x100000000ULL,   /* VMA 0: Small  */
                         0x200000000ULL,   /* VMA 1: Medium */
                         0x400000000ULL }; /* VMA 2: Large  */
/* Kernel: 1 VMA tại MM64_KERNEL_BASE (0xffff800000000000) */
/* User:   3 VMA tại bases[0], bases[1], bases[2] */
```

Mỗi VMA có danh sách vùng trống riêng. `get_free_vmrg_area()` tìm vùng
trống vừa đầu tiên trong VMA đã chọn. Nhiều vùng nhỏ trong cùng VMA
có thể dùng chung một trang. Trong demo DMA, `kmalloc` lấy các frame
liên tiếp cho hai buffer kernel để thiết bị nhận một địa chỉ bus
bắt đầu và một độ dài cho mỗi dải.

### 4.3 Sơ đồ dịch địa chỉ 5 cấp

```
 Địa chỉ ảo 64-bit (canonical form):
 ┌────────┬────────┬────────┬────────┬────────┬────────────┐
 │ Sign   │  PGD   │  P4D   │  PUD   │  PMD   │   PT       │ Offset │
 │ extend │ [56:48]│ [47:39]│ [38:30]│ [29:21]│  [20:12]   │ [11:0] │
 │ [63:57]│ 9 bit  │ 9 bit  │ 9 bit  │ 9 bit  │  9 bit     │ 12 bit │
 └────┬───┴────┬───┴────┬───┴────┬───┴────┬───┴────┬───────┴────┬───┘
      │        │        │        │        │        │            │
      │        v        v        v        v        v            │
      │    ┌───────┐ ┌───────┐ ┌───────┐ ┌───────┐ ┌───────┐   │
      │    │  PGD  │→│  P4D  │→│  PUD  │→│  PMD  │→│  PT   │   │
      │    │ Table │ │ Table │ │ Table │ │ Table │ │ Table │   │
      │    │ 512   │ │ 512   │ │ 512   │ │ 512   │ │ 512   │   │
      │    │ entry │ │ entry │ │ entry │ │ entry │ │ entry │   │
      │    │ 4KiB  │ │ 4KiB  │ │ 4KiB  │ │ 4KiB  │ │ 4KiB  │   │
      │    └───────┘ └───────┘ └───────┘ └───────┘ └───┬───┘   │
      │                                                 │       │
      │          PTE format (leaf entry):               v       v
      │    ┌─────┬─────┬──────┬──────────┬──────────┐    ┌────────────────┐
      │    │ P   │ S   │ D/R  │ USRNUM   │   FPN    │    │ Frame * 4096   │
      │    │[31] │[30] │[29:28]│ [27:16] │ [15:0]  │    │   + Offset     │
      │    └─────┴─────┴──────┴──────────┴──────────┘    └────────────────┘
      │     P=Present, S=Swapped, D=Dirty, R=Reserved
      │     FPN: Frame Page Number (16 bit → max 65,536 frames → 256 MiB)
```

**Hiện thực hàm dịch địa chỉ (`mm64.c`):**

```c
/* Trích xuất 5 index từ địa chỉ ảo */
int get_pd_from_address(addr_t address, addr_t *pgd, addr_t *p4d,
                        addr_t *pud, addr_t *pmd, addr_t *pt)
{
    *pgd = (address >> 48) & 511;   /* PGD: bit [56:48] */
    *p4d = (address >> 39) & 511;   /* P4D: bit [47:39] */
    *pud = (address >> 30) & 511;   /* PUD: bit [38:30] */
    *pmd = (address >> 21) & 511;   /* PMD: bit [29:21] */
    *pt  = (address >> 12) & 511;   /* PT:  bit [20:12] */
    return 0;
}

/* Dịch VA → PA: đi qua 5 cấp bảng phân trang */
int mm64_translate(struct mm_struct *mm, struct memphy_struct *ram,
                   addr_t address, addr_t *physical)
{
    mm->translations++;
    entry = pte_get_entry(mm, address >> 12, NULL);  /* 5 lần walk */
    if (!(entry & PAGING_PTE_PRESENT_MASK))
        return -EFAULT;  /* Page fault */
    frame = PAGING_PTE_FPN(entry);                   /* Lấy FPN 16-bit */
    *physical = frame * 4096 + (address & 4095);     /* FPN * pagesize + offset */
    return 0;
}
```

**Hàm `pte_slot()` – tìm/tạo PTE entry qua 5 cấp:**

```c
static addr_t *pte_slot(struct mm_struct *mm, addr_t page, int create)
{
    /* Trích 5 index từ page number */
    get_pd_from_pagenum(page, &indexes[0..4]);
    
    table = mm->pgd;  /* Bắt đầu từ PGD */
    for (level = 0; level < 4; level++) {
        mm->walk_reads++;  /* Đếm số lần đọc bảng phân trang */
        if (table[indexes[level]] == 0) {
            if (!create) return NULL;  /* Lazy: không tạo nếu chỉ đọc */
            child = calloc(512, sizeof(addr_t));  /* Tạo bảng con 4KiB */
            table[indexes[level]] = (uintptr_t) child;
            mm->table_pages++;  /* Đếm số bảng đã tạo */
        }
        table = (addr_t*) table[indexes[level]];  /* Đi xuống cấp tiếp */
    }
    mm->walk_reads++;
    return &table[indexes[4]];  /* Trả con trỏ đến leaf PTE */
}
```

### 4.4 User/Kernel Space Separation

Mỗi PID có PGD riêng cho các địa chỉ user và bảng vùng `symrgtbl[]`.
Các PGD tham chiếu cùng nhánh kernel ở mục 511. VMA kernel bắt đầu tại
`0xffff800000000000`. ID một vùng kernel vẫn tra trong bảng vùng của PID
đã cấp phát nó. `read` và `write` trên một vùng kernel trả lỗi quyền truy cập.

Ví dụ `copy_from_user 0 2 0 8192` đi qua đường gọi sau.

```text
CPU → libkmem_copy_from_user → _syscall(krnl, pid, 17, &regs)
    → __sys_memmap → mm_find_process(krnl, pid)
    → mm_copy_regions → mm64_translate → MEMPHY_read / MEMPHY_write
```

`regs` chứa phép toán, hai ID vùng, offset và kích thước. Kernel dùng PID
để tra PCB nội bộ, kiểm tra biên và chiều copy. `copy_to_user` làm theo
chiều ngược lại. Syscall 18 cũng nhận PID và các giá trị vùng theo cách này.

Trong `input/proc/dma`, sau năm lệnh cấp phát đầu tiên, trạng thái các vùng
của PID 1 như dưới đây. Địa chỉ ảo được xác định từ các VMA và lần tăng
`sbrk` đầu tiên trong kịch bản.

| ID | Không gian | Địa chỉ bắt đầu | Kích thước | Trang sử dụng |
|----|-------------|-----------------|------------|---------------|
| 0 | User, VMA 2 | `0x0000000400000000` | 8192 byte | 2 |
| 1 | User, VMA 2 | `0x0000000400002000` | 8192 byte | 2 |
| 2 | Kernel | `0xffff800000000000` | 8192 byte | 2, frame liên tiếp |
| 3 | Kernel | `0xffff800000002000` | 8192 byte | 2, frame liên tiếp |
| 4 | User, VMA 0 | `0x0000000100000000` | 16 byte | 1 |

Sau khi chạy DMA và đọc kết quả, chương trình gọi `free` cho vùng 0–3.
Vùng 4 và các trang user còn ánh xạ được thu hồi khi PID kết thúc.

### 4.5 Cấp phát frame và SWAP

`src/mm-memphy.c` quản lý frame 4 KiB của RAM. `init_memphy()` tạo mảng
byte và một nút cho mỗi frame hoàn chỉnh. `MEMPHY_takefp()` chuyển nút từ
danh sách rảnh sang danh sách đang dùng. `MEMPHY_put_freefp()` đưa frame
về danh sách rảnh theo thứ tự FPN sau khi kiểm tra vùng DMA đang dùng.
Các thao tác đọc/ghi dữ liệu của CPU đi qua `sysbus_cpu_read()` và
`sysbus_cpu_write()`.

Simulator đọc cấu hình SWAP và khởi tạo các thiết bị được bật. Đường cấp
phát hiện trả `-ENOMEM` khi RAM hết frame. Việc bắt buộc thay trang thuộc
phạm vi giảng viên quyết định ở §3.2, tr. 26. Hai cấu hình RAM dưới 4096
byte của bộ mẫu vẫn đọc được, nhưng không cấp được một frame MM64.

### 4.6 Cấp phát liên tục cho buffer kernel

`kmalloc` dùng `mm64_map_contiguous()` tìm một dải frame liên tiếp từ
danh sách rảnh. Sau khi giữ đủ frame, MMU ánh xạ từng trang kernel và
khởi tạo dữ liệu bằng 0. Nếu thiếu frame, hàm trả lỗi. Nếu ánh xạ dở dang
thất bại, hàm thu hồi các frame đã giữ. Việc giữ dải frame liên tiếp giúp một descriptor DMA
chứa được địa chỉ bus đầu dải và số byte cần sao chép.

### 4.7 Thống kê MMU

`print_pgtbl()` in số lần dịch địa chỉ (`translations`), số mục bảng được
tra qua `pte_slot()` (`walk_reads`) và dung lượng bảng của PID
(`table_bytes`). `walk_reads` gồm cả lần tra mục trong các thao tác quản
lý ánh xạ. `table_bytes` bằng số bảng còn cấp nhân 4096 byte, tính cả PGD
của PID và loại phần nhánh kernel được chia sẻ. Số đo `os_dma` ở mục 7
là 16.406 lần dịch, 82.074 lần tra mục và 28.672 byte, tương ứng bảy bảng.

---

## 5. Module DMA Co-processor – Cơ chế bất đồng bộ

### 5.1 Yêu cầu đề bài

Theo Chương 1, slide 22 và Hình 8, §2.3 của đề, CPU phát yêu cầu DMA rồi
tiếp tục thực thi. DMA chạy riêng, sau đó báo CPU bằng sự kiện hoàn tất
để CPU xử lý kết quả. Mô hình Verilator đi kèm đề thực hiện việc truyền.

### 5.2 Từ lệnh DMA đến địa chỉ bus

1. `dma_memcpy source destination offset size` gọi syscall 18 với PID và
   bốn đối số. Offset giống nhau cho vùng nguồn và đích.
2. Kernel tra PID, kiểm tra vùng và biên. `mm_dma_map_buffers()` chọn bảng
   trang user hoặc kernel theo vùng rồi dùng MMU lấy địa chỉ đầu và kiểm
   tra các frame tiếp theo. Cả hai dải phải đang nằm trong RAM, vật lý
   liên tục và không chồng lên nhau.
3. `dma_submit()` giữ hai dải RAM, đặt trạng thái `QUEUED`, đánh thức
   worker rồi trả về CPU. Descriptor chứa địa chỉ bus RAM 64 bit và
   chiều dài tính theo byte.
4. Mô hình dùng bus dữ liệu 32 bit. Các hàm DPI lấy và ghi byte theo
   little-endian. Nếu dải kết thúc giữa một từ 32 bit, cầu nối RAM chỉ
   đọc/ghi số byte còn lại trong dải. Ví dụ copy 3 byte chỉ đổi ba byte
   đích.

### 5.3 Hoàn tất và xử lý ngắt

```text
CPU → syscall 18 → submit → CPU tiếp tục chạy lệnh độc lập
                       ↘ DMA worker → Verilator → RAM
                                          ↓ cạnh lên ch_done
  CPU lấy kết quả ← cờ pending ← SIGUSR1 ← worker công bố COMPLETE
```

`dma_done_callback()` đếm cạnh lên của `ch_done`. Khi model đã kết thúc,
worker nhả reservation và lưu kết quả rồi gọi hàm thông báo mà OS đăng
ký. OS gửi `SIGUSR1`. Handler chỉ đặt cờ atomic. Tại ranh giới lệnh, một
CPU lấy cờ, thu kết quả theo PID và đưa kênh về `IDLE`. Acknowledgement
này giữ kết quả cũ đến khi được xử lý. Testbench độc lập lấy kết quả
trực tiếp từ driver.

VCD của `os_dma` cho thấy một cạnh lên `ch_done`. Chân `irq` luôn bằng
0 trong descriptor của model đi kèm vì `intr_en` được đặt bằng 0. CPU
nhận ngắt mô phỏng qua `SIGUSR1` từ sự kiện `ch_done`.

### 5.4 Hai nhánh chạy đồng thời

`os_dma` ghi và đọc vùng 4 trong khi DMA sao chép từ vùng 2 sang vùng 3.
Khi lệnh cần vùng đang bị DMA giữ, CPU trả tiến trình vào hàng và thử lại
lệnh ở lần được điều phối tiếp theo. `channel_lock` bảo vệ các lần đổi
trạng thái và kết quả. `memory_lock` bảo vệ thao tác RAM và dải được giữ.
Worker nhả `channel_lock` trong lúc clock mô hình. Mục 7 ghi số lệnh CPU
thực tế hoàn thành từ lúc worker chạy đến cạnh `ch_done`.

---

## 6. Module Synchronization – Đồng bộ hóa tài nguyên

### 6.1 Bảng tài nguyên dùng chung và mutex

| Mutex | Tệp | Phạm vi | Kiểu | Tài nguyên được bảo vệ |
|-------|------|------|------|------------------------|
| `queue_lock` | `src/sched.c` | Static | `pthread_mutex_t` | 140 hàng đợi MLQ `mlq_ready_queue[]`, `running_list`, biến `priority`, `remaining` |
| `mmvm_lock` | `src/libmem.c` | Global | `pthread_mutex_t` | Bảng phân trang (PGD→PT), danh sách frame (`free_fp_list`, `used_fp_list`), process registry (`krnl->processes`), symbol table (`symrgtbl[]`), DMA buffer mapping |
| `memory_lock` | `src/sysbus.c` | Static | `pthread_mutex_t` | RAM storage array, dải địa chỉ DMA reserved (`dma_source`, `dma_destination`, `dma_length`), bus error flag |
| `channel_lock` | `src/dma.c` | Static | `pthread_mutex_t` | DMA descriptor (`request`), trạng thái channel (`state`), cờ `started`/`stopping`/`ready`, condition variable `channel_changed` |
| `timer_lock` | `src/timer.c` | Static | `pthread_mutex_t` | Global tick counter (`ticks`), event list, condition variable `changed` |

### 6.2 Hai trường hợp cần đồng bộ

Khi hai CPU lấy tiến trình cùng lúc, `queue_lock` bảo vệ cả thao tác lấy
PCB ra khỏi hàng đợi lẫn đánh dấu PCB đang chạy. Loader cũng dùng khóa
này khi thêm PCB mới. Ví dụ về việc chạy trùng PCB nằm ở câu cuối mục 9.

DMA ghi lần lượt các từ vào dải đích. Nếu CPU đọc giữa chừng, các byte
đầu có thể đã đổi còn các byte sau vẫn giữ dữ liệu cũ. Trong lúc dải
đang được giữ cho DMA, `sysbus_cpu_read()` trả `-EBUSY` nếu CPU đọc dải
đích. CPU giữ nguyên PC và thử lại lệnh khi tiến trình được cấp CPU.

### 6.3 Thứ tự lấy lock

| Đường thực thi | Thứ tự khi giữ nhiều lock |
|----------------|---------------------------|
| `__sys_dma_memcpy()` → `dma_submit()` → `sysbus_dma_reserve()` | `mmvm_lock → channel_lock → memory_lock` |
| Worker thu hồi dải RAM | `channel_lock → memory_lock` |
| CPU truy cập RAM hoặc trả frame | `mmvm_lock → memory_lock` |
| Kernel kiểm tra PID còn DMA khi dọn tiến trình | `mmvm_lock → channel_lock` |

Trong các đường trên, `sysbus.c` nhả `memory_lock` trước khi trở về
caller và không lấy thêm hai lock kia. Scheduler kết thúc thao tác dưới
`queue_lock` trước khi CPU đi vào xử lý bộ nhớ. Timer dùng
`timer_lock` riêng cho slot và danh sách event. Signal handler chỉ đặt
cờ, vì lấy lại một mutex từ handler khi luồng đang giữ chính mutex đó
có thể làm nó tự chờ.

### 6.4 Timer

Mỗi CPU và loader đăng ký một event. `next_slot()` đánh dấu event đã
xong slot và đợi biến `ticks` thay đổi. Timer tăng `ticks` sau khi mọi
event còn hoạt động đã xong, rồi đánh thức chúng. Điều kiện kiểm tra
trong vòng lặp cùng `timer_lock` để việc đánh thức sớm không làm một
CPU chạy nhiều lần trong cùng slot. DMA worker không đăng ký event vì
mô hình có clock riêng.

---


## 7. Kết quả kiểm thử

Chạy trên Ubuntu 24.04.5 LTS (WSL2), kernel
`6.18.58.1-microsoft-standard-WSL2`, GCC 13.3.0 và Verilator 5.020.

### 7.1 Kiểm thử chức năng

| Lệnh | Kết quả quan sát |
|------|------------------|
| `make -j3 all os-fault-tests` | Tạo được các binary Linux ELF. |
| `make dma-tests` | Qua kiểm tra địa chỉ cuối RAM, byte lẻ, thứ tự byte, RAM chung, tranh chấp và thu kết quả. |
| `make dma-cpu-tests` | Qua đường CPU → PID syscall → MMU → RTL → RAM. Sao chép 262.144 byte, một callback, 65.450 lệnh CPU trong khoảng DMA hoạt động và 297.729 vòng đọc/ghi MMU trong vòng thử. |
| `make runtime-tests` | Qua kiểm tra giới hạn hàng, quota MLQ, round-robin, điều phối đồng thời và khởi động lại timer. |
| `python3 -m unittest discover -s tests -p 'test_*.py' -v` | 20 test đạt, gồm lỗi tạo thread, copy 3 byte và ghi VCD qua binary OS. |
| `DMA_TRACE=dma.vcd ./os os_dma` | Exit 0, tạo VCD 587.714 byte trong lần đo. |
| `./os os_stress_concurrency` | Exit 0, tám PID kết thúc; bốn lượt DMA 4.096 byte, mỗi lượt có một callback. |

Bộ đếm lệnh CPU trong DMA chỉ tăng với các lệnh hoàn thành khi worker
đang chạy và chưa nhận `ch_done`. Số lệnh và số vòng của test phụ thuộc
vào cách Linux điều phối các luồng giữa các lần chạy.

### 7.2 Bộ cấu hình `input/`

| Cấu hình | Exit | Kết quả |
|----------|-----:|---------|
| `sched`, `sched_0`, `sched_1` | 0 | Các tiến trình kết thúc. |
| `os_dma`, `os_stress_concurrency` | 0 | Kết quả DMA được xử lý. |
| `os_sc`, `os_syscall_list` | 0 | In đối số 1 của syscall 440 và in bảng syscall. |
| `os_1_singleCPU_mlq`, `os_1_singleCPU_mlq_paging` | 1 | `m0s` ghi ở offset 1000 trong vùng 100 byte, báo `-EFAULT`. |
| `os_0_mlq_paging` | 1 | `p0s` ghi vùng 2 chưa cấp phát, báo `-EFAULT`. |
| `os_1_mlq_paging` | 1 | Gặp hai lỗi vùng của `m0s` và `p0s`. |
| `os_2_mlq_paging`, `os_2_singleCPU_mlq_paging` | 1 | `m2s` copy vào vùng kernel 4 trước khi `kmalloc` vùng này, báo `-EFAULT`. |
| `os_1_mlq_paging_small_1K` | 1 | File cấp 2048 byte RAM. Không đủ một frame 4096 byte, báo `-ENOMEM`. |
| `os_1_mlq_paging_small_4K` | 1 | Chỉ một frame, có tiến trình hết frame và `p0s` vẫn có lỗi vùng. |
| `os_syscall` | 1 | `sc2` gặp `-ENOMEM` ở lệnh `alloc` vì RAM 2048 byte. Lệnh sau đó hỏi syscall 101, số không có đặc tả trong đề và không có trong bảng hiện tại. |

Các input và output mẫu giữ nguyên từ ZIP. Kết quả có thể khác trace
gốc khi chạy với trang 4 KiB, kiểm tra biên vùng và các luồng chạy đồng
thời. Điều này cũng giải thích vì sao tăng RAM chỉ giúp trường hợp thiếu
frame.

### 7.3 Kết quả `./os os_dma`

Các dòng dưới đây được trích từ một lần chạy WSL2.

```text
READ PID 1 region 4 offset 0 value 42
DMA interrupt: PID 1 status 0 bytes 4100 callbacks 1 CPU instructions during DMA=3
READ PID 1 region 1 offset 2 value 0
READ PID 1 region 1 offset 3 value 129
READ PID 1 region 1 offset 4095 value 254
READ PID 1 region 1 offset 4096 value 255
READ PID 1 region 1 offset 4102 value 77
READ PID 1 region 1 offset 4103 value 0
MMU PID 1: translations=16406 walk_reads=82074 table_bytes=28672
```

DMA chép 4100 byte từ offset 3 đến hết offset 4102. Hai byte ở ngoài
dải, offset 2 và 4103, giữ giá trị 0 ở vùng đích. Giá trị 201 và 202 chỉ
được ghi ở vùng nguồn trong ví dụ. Vùng 4 chứa byte 42 do CPU ghi độc lập.

---

## 8. Lệnh chạy demo

Từ thư mục chứa `Makefile`, chạy trên Linux hoặc WSL2.

```sh
make os dma
./os sched_0
./os os_sc
./os os_dma
```

`sched_0` cho log Gantt, `os_sc` chạy ví dụ syscall ở §1.6.3 của đề,
và `os_dma` in kết quả DMA và số liệu MMU. Các lệnh
kiểm thử nằm cùng bảng kết quả ở mục 7 và trong [README.md](README.md).

---

## 9. Trả lời câu hỏi đề bài

### 9.1 Giao diện syscall chung (§1.6.2, tr. 9)

Một điểm vào thống nhất giúp chương trình gọi các thao tác theo cùng
quy ước tham số và mã lỗi. Kernel gom phần tra syscall, kiểm tra đầu vào
và chuyển đến handler. Chương trình dễ chuyển sang hệ có cùng giao diện.
Phần chuyển tiếp và kiểm tra có chi phí, nhất là nếu mỗi lần gọi chỉ
truyền ít dữ liệu. Từng loại tài nguyên vẫn có điều kiện riêng như biên
vùng nhớ hay thiết bị bận. Handler phải trả mã lỗi phù hợp và giữ được
hành vi riêng khi giao diện chung không diễn đạt hết khả năng của thiết
bị. Giao diện nhiều thao tác chuyên biệt có thể thuận lợi cho tối ưu
thiết bị và khó thay thế hơn khi đổi hệ thống.

### 9.2 Syscall chạy quá lâu (§1.6.3, tr. 11)

OS có thể theo dõi thời gian bằng timer. Khi syscall chờ I/O, kernel có
thể cho tiến trình chờ sự kiện, chạy tiến trình khác và đánh thức tiến
trình khi thiết bị báo xong hoặc hết thời hạn. Khi hết hạn, handler hủy
tác vụ nếu thiết bị hỗ trợ, thu hồi tài nguyên và trả mã lỗi phù hợp, ví
dụ `-ETIMEDOUT`. Việc dừng cưỡng bức khi handler đang cập nhật dữ liệu
chung có thể để lại trạng thái dở dang. Trong mô phỏng này, timer time
slot không ngắt giữa syscall C. DMA gửi việc sang worker, và wrapper
có giới hạn số nhịp của riêng lần truyền.

### 9.3 Lợi ích của các chính sách MLQ (§2.1, tr. 13)

Hàng riêng tách tiến trình theo ưu tiên. Ưu tiên có số nhỏ được quota
lớn hơn. Quota hữu hạn và đi vòng qua các hàng tạo cơ hội cho cả hàng
ưu tiên thấp khi nhiều hàng cùng có việc. Round-robin trong một hàng
phân thời gian CPU cho các tiến trình cùng ưu tiên. Time slice nhỏ
giúp chuyển lượt sớm nhưng tạo thêm lần điều phối. Time slice lớn giảm
số lần điều phối và có thể tăng thời gian chờ của tiến trình đến sau.

### 9.4 Kết hợp phân vùng logic và phân trang (§2.2.1, tr. 17)

Phân vùng theo chức năng hoặc kích thước giúp đặt chính sách quản lý
và kiểm tra biên cho từng nhóm dữ liệu. Từng vùng có một dải ảo liên
tục, còn các trang bên trong có thể dùng những frame RAM rời nhau.
Nhờ vậy, ứng dụng giữ được cấu trúc logic của các vùng và hệ thống bớt
phụ thuộc vào một khối vật lý lớn. Phân trang thuần túy xử lý ánh xạ
theo kích thước trang; VMA bổ sung thông tin từng vùng và cách cấp phát.

### 9.5 Lợi ích khi mở rộng bảng trang lên N cấp (§2.2.3, tr. 18)

Nhiều cấp cho phép chỉ tạo bảng con ở phần không gian địa chỉ đang được
ánh xạ. Nếu dùng bảng phẳng cho toàn bộ 57 bit với trang 4 KiB và mỗi
mục 8 byte thì cần `2^(57−12) × 8 = 256 TiB`. Mỗi bảng của MM64 hiện
có 512 mục và tốn 4 KiB. Đổi lại, một lần dịch cần tra tối đa năm cấp
và vùng ánh xạ phân tán có thể làm tăng số bảng trung gian.

### 9.6 Phân trang và cấp phát liên tục (§2.2.4, tr. 19)

Cấp phát liên tục dễ tính địa chỉ vật lý từ địa chỉ đầu và phù hợp với
descriptor DMA tuyến tính. Khi bộ nhớ có nhiều lỗ rải rác, tổng chỗ
trống có thể đủ nhưng không có dải đủ dài. Phân trang cho phép ghép các
frame rời nhau cho vùng user và tránh yêu cầu tìm một khối liên tục. Chi
phí là bảng trang, số lần dịch và phần còn thừa trong trang cuối. Bản
này dùng phân trang cho user, đồng thời giữ khả năng cấp phát RAM liên
tục cho buffer kernel.

### 9.7 Điều gì xảy ra nếu thiếu đồng bộ? (§2.4, tr. 25)

Hai CPU có thể cùng thấy hàng đợi có PID 5 và cùng lấy PCB của PID 5.
Khi cùng sửa PC của nó, cả hai có thể chạy trùng một lệnh hoặc làm mất
một lần tăng PC. `queue_lock` bao bọc cả lấy từ hàng và đánh dấu đang
chạy. Với DMA, một mutex cho từng thao tác RAM cũng chưa đủ để bảo đảm
toàn bộ dải đã chép xong. Reservation chặn CPU đọc dải đích đang chép
và chặn ghi vào cả hai dải đến khi DMA kết thúc.

## 10. Tài liệu đối chiếu

- Đề `hk261_ossim_demacOprx`, §1.6 về syscall, §2 về các module và §3 về yêu cầu nộp.
- Slide Chương 1 về I/O và ngắt, Chương 2 về syscall, Chương 4 về signal, Chương 5 về lập lịch.
- Slide Chương 6 về đồng bộ, Chương 8 về phân trang và Chương 9 về bộ nhớ ảo.
