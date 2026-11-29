# BÁO CÁO BÀI TẬP LỚN HỆ ĐIỀU HÀNH

> **Môn học:** CO2018 – Nguyên lý Hệ điều hành  
> **Học kỳ:** HK261 – Năm học 2025–2026  
> **Trường:** Đại học Bách khoa TP.HCM (HCMUT) – ĐHQG-HCM  
> **Đề bài:** Simple OS Simulation – demacOprx release  
> **Ngôn ngữ:** C (GNU C11), C++ (GNU++17) cho phần Verilator  
> **Coding style:** GNU coding style (Section 3.1 đề bài)

---

## Danh sách thành viên

| STT | MSSV | Họ và tên | Nhiệm vụ chính |
|-----|------|-----------|-----------------|
| 1 | xxxxxxx | (Tên TV1) | Scheduler – MLQ |
| 2 | xxxxxxx | (Tên TV2) | Memory Management – MM64 5-level Paging |
| 3 | xxxxxxx | (Tên TV3) | Virtual Memory – User/Kernel Space, VMA |
| 4 | xxxxxxx | (Tên TV4) | DMA Co-processor – Verilator RTL |
| 5 | xxxxxxx | (Tên TV5) | Synchronization, Tích hợp & Kiểm thử toàn hệ thống |

---

## Mục lục

1. [Tổng quan kiến trúc hệ thống](#1-tổng-quan-kiến-trúc-hệ-thống)
2. [Cấu hình hệ thống và định dạng đầu vào](#2-cấu-hình-hệ-thống-và-định-dạng-đầu-vào)
3. [Module Scheduler – Multi-Level Queue](#3-module-scheduler--multi-level-queue)
4. [Module Memory Management – MM64 5-Level Paging](#4-module-memory-management--mm64-5-level-paging)
5. [Module DMA Co-processor – Cơ chế bất đồng bộ](#5-module-dma-co-processor--cơ-chế-bất-đồng-bộ)
6. [Module Synchronization – Đồng bộ hóa tài nguyên](#6-module-synchronization--đồng-bộ-hóa-tài-nguyên)
7. [Cấu trúc mã nguồn chi tiết](#7-cấu-trúc-mã-nguồn-chi-tiết)
8. [Kết quả kiểm thử](#8-kết-quả-kiểm-thử)
9. [Hướng dẫn biên dịch và chạy](#9-hướng-dẫn-biên-dịch-và-chạy)
10. [Trả lời câu hỏi đề bài (Section 3.3)](#10-trả-lời-câu-hỏi-đề-bài-section-33)
11. [Kết luận](#11-kết-luận)

---

## 1. Tổng quan kiến trúc hệ thống

### 1.1 Mô tả chung

Simple OS mô phỏng một hệ điều hành đa CPU trên user-space Linux, bao gồm:

- **Scheduler** dùng Multi-Level Queue (MLQ) với 140 mức ưu tiên.
- **Memory Manager** dùng bảng phân trang 5 cấp 64-bit (PGD → P4D → PUD → PMD → PT) với MacOS-style segregated VMA.
- **DMA Co-processor** chạy trên mô hình phần cứng Verilator RTL, tương tác bất đồng bộ với CPU qua interrupt.
- **System Bus** (`sysbus`) làm trung gian truy cập RAM giữa CPU và DMA.
- **Timer** đồng bộ tất cả thread theo time slot.
- **Syscall table** xử lý các system call liên quan đến bộ nhớ và DMA.

### 1.2 Sơ đồ kiến trúc tổng thể

```mermaid
flowchart TD
    CONFIG["input/ config file\n(os_dma, os_1_singleCPU_mlq_paging, ...)"] --> MAIN["main() — os.c\nĐọc config, khởi tạo RAM/SWAP/Scheduler/DMA"]
    MAIN --> TIMER["Timer Thread\n(timer.c)\nĐếm time slot, đồng bộ tất cả thread"]
    MAIN --> LOADER["Loader Thread\n(os.c → loader.c)\nNạp process theo thời điểm"]
    MAIN --> CPU0["CPU 0 Thread\n(os.c → cpu.c)\nThực thi instruction"]
    MAIN --> CPU1["CPU N Thread\n(os.c → cpu.c)"]
    MAIN --> DMA_INIT["dma_start()\nKhởi tạo DMA Worker Thread"]

    LOADER --> |"add_proc()"| SCHED["Scheduler — sched.c\nMLQ 140 hàng đợi\nqueue_lock mutex"]
    CPU0 --> |"get_proc()"| SCHED
    CPU1 --> |"get_proc()"| SCHED
    CPU0 --> |"put_proc()"| SCHED

    CPU0 --> |"run() — cpu.c"| INST["Instruction Execution\nCALC, ALLOC, FREE, READ, WRITE\nKMALLOC, COPY_FROM/TO_USER\nDMA_MEMCPY, SYSCALL"]

    INST --> |"liballoc/libfree/libread/libwrite"| SYSCALL["Syscall Layer\nsyscall.c → sys_mem.c\nmmvm_lock mutex"]
    SYSCALL --> MM["Memory Manager\nlibmem.c + mm64.c + mm-vm.c\n5-level paging, VMA"]
    MM --> MEMPHY["Physical Memory\nmm-memphy.c\nFrame list (free/used)"]
    MEMPHY --> SYSBUS["System Bus — sysbus.c\nmemory_lock mutex\nCPU read/write + DMA reserve"]

    INST --> |"libmem_dma_memcpy()"| SYS_DMA["sys_dma.c\nDịch VA→bus addr\ndma_submit()"]
    SYS_DMA --> DMA["DMA Engine — dma.c\nchannel_lock mutex\nWorker thread"]
    DMA --> VERILATOR["Verilator RTL Model\ndpi_rtl.cpp\nVdma_top (SystemVerilog)"]
    VERILATOR --> SYSBUS
    VERILATOR -.->|"dma_done_callback()"| DMA
    DMA -.->|"state=COMPLETE"| CPU0
    CPU0 --> |"handle_dma_interrupt()"| IRQ["Interrupt Handler\nDọn kết quả DMA\nIn thống kê"]
```

### 1.3 Luồng hoạt động chi tiết

**Bước 1 – Khởi tạo (`main()` trong `os.c`):**
1. Đọc file cấu hình từ `input/<tên_config>` → xác định time_slice, số CPU, số process, kích thước RAM và 4 swap device.
2. Gọi `init_memphy()` khởi tạo RAM vật lý (mảng byte + danh sách frame rời).
3. Gọi `init_memphy()` cho tối đa 4 swap device.
4. Gọi `init_mm()` khởi tạo kernel `mm_struct` (bảng phân trang kernel, VMA kernel).
5. Gọi `sysbus_bind_ram()` gắn RAM vào system bus.
6. Gọi `dma_start()` khởi tạo DMA worker thread + Verilator simulation context.
7. Gọi `init_scheduler()` khởi tạo 140 hàng đợi MLQ.
8. Tạo `attach_event()` cho mỗi CPU thread và loader thread → đăng ký với timer.
9. Gọi `start_timer()` → bắt đầu đếm time slot.

**Bước 2 – Nạp process (`loader_routine()`):**
1. Duyệt qua mảng `launches[]`, chờ đến `current_time() >= launches[i].time`.
2. Gọi `calloc()` cấp phát `mm_struct` cho process.
3. Gọi `init_mm()` → tạo PGD (512 entry), gắn kernel P4D (PGD[511] chung), tạo 3 VMA user (Small/Medium/Large).
4. Gọi `mm_register_process()` → thêm vào linked list `krnl->processes`.
5. Gọi `add_proc()` → đưa vào hàng đợi MLQ theo priority.

**Bước 3 – Thực thi process (`cpu_routine()`):**
1. Vòng lặp chính:
   - Nếu `atomic_exchange(&dma_irq_pending, 0)` báo có `SIGUSR1`, gọi `handle_dma_interrupt()` ở ranh giới instruction (bottom half).
   - Nếu process đã thực thi hết code → `release_process()` (giải phóng bộ nhớ, page table).
   - Nếu hết time slice → `requeue_process()` (đưa lại vào MLQ).
   - Nếu không có process → `get_proc()` lấy process mới.
   - Gọi `run()` thực thi 1 instruction.
   - Gọi `next_slot()` chờ timer tick.
2. Khi `loader_done` và `queue_empty()` → CPU thread thoát.

**Bước 4 – Dọn dẹp:**
1. Gọi `dma_shutdown()` → chờ DMA worker thread kết thúc.
2. Gọi `handle_dma_interrupt()` lần cuối.
3. Gọi `stop_timer()`.
4. Giải phóng toàn bộ process còn lại trong registry.
5. Giải phóng RAM, swap, scheduler.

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
| `calc` | 0 | Thực hiện phép tính (chỉ dùng CPU, không truy cập bộ nhớ) | `calc` |
| `alloc` | 2 | Cấp phát `arg0` bytes vào symbol register `arg1`. VMA tự động chọn theo kích thước (MacOS-style) | `alloc 8192 0` |
| `free` | 1 | Giải phóng vùng nhớ tại symbol `arg0` | `free 0` |
| `read` | 3 | Đọc 1 byte từ region `arg0` offset `arg1`, lưu vào register `arg2` | `read 4 0 9` |
| `write` | 3 | Ghi byte `arg0` vào region `arg1` offset `arg2` | `write 42 4 0` |
| `kmalloc` | 2 | Cấp phát `arg0` bytes trong kernel space, gán vào symbol `arg1`. Vùng vật lý liên tục (contiguous) | `kmalloc 8192 2` |
| `copy_from_user` | 4 | Sao chép từ user region `arg0` sang kernel region `arg1`, offset `arg2`, length `arg3` | `copy_from_user 0 2 0 8192` |
| `copy_to_user` | 4 | Sao chép từ kernel region `arg0` sang user region `arg1`, offset `arg2`, length `arg3` | `copy_to_user 3 1 0 8192` |
| `dma_memcpy` | 4 | Yêu cầu DMA truyền dữ liệu: source region `arg0`, dest region `arg1`, offset `arg2`, length `arg3` | `dma_memcpy 2 3 3 4100` |
| `syscall` | 1-4 | Gọi system call number `arg0` | `syscall 18` |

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

Hiệu ứng: Queue có priority thấp (ưu tiên cao) được phục vụ trước. Trong cùng một mức priority, các process được phục vụ round-robin (FIFO). Khi hết slot cho một queue, scheduler chuyển sang queue kế tiếp.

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

### 3.5 Xử lý process bị block bởi DMA

Khi process kết thúc code nhưng DMA vẫn đang chạy cho PID đó (`dma_pid_busy(pid)` = true):
- **Không block CPU chờ DMA.** Thay vào đó, `requeue_process()` đưa process quay lại hàng đợi ready.
- CPU chuyển sang process khác.
- Ở lần dispatch sau, nếu DMA đã xong → `release_process()` bình thường.

Đây là điểm khác biệt quan trọng so với cách làm sai (dùng mutex/semaphore block CPU chờ DMA).

### 3.6 Gantt Diagram minh họa

Ví dụ `os_1_singleCPU_mlq_paging` (1 CPU, time_slice=2, 8 processes):

```
Thời điểm nạp:
  t=1:  s3  (prio=3, slot=137)    →  11 instruction calc
  t=3:  m0s (prio=3, slot=137)    →  ...
  t=4:  s4  (prio=4, slot=136)    →  ...
  t=5:  s2  (prio=3, slot=137)    →  ...
  t=7:  p1s (prio=2, slot=138)    →  10 instruction calc
  t=9:  s0  (prio=1, slot=139)    →  15 instruction calc
  t=11: m1s (prio=2, slot=138)    →  ...
  t=16: s1  (prio=0, slot=140)    →  ...

Gantt (CPU 0, time_slice=2, đơn giản hóa):

Slot: | 1   2 | 3   4 | 5   6 | 7   8 | 9  10 | 11 12 | ... | 16  17 |
CPU0: | s3 s3 | m0s   | s4 s4 | p1s   | s0 s0 | m1s   | ... | s1  s1 |
        prio3   prio3   prio4   prio2   prio1   prio2         prio0

Quy tắc: Mỗi lần dispatch, process chạy tối đa 2 slot (time_slice=2).
Sau đó requeue → scheduler chọn process ưu tiên cao nhất có sẵn.
Priority nhỏ hơn = ưu tiên cao hơn.
```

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
│  - Phân loại VMA theo kích thước (MacOS-style)               │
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

### 4.2 MacOS-style Segregated VMA Layout

Theo yêu cầu đề bài HK261 (Section 2.2.1, trang 15; MacOS Virtual Memory Regions trang 31), bộ nhớ ảo user space được chia thành 3 vùng theo **kích thước đối tượng**:

```
 User Virtual Address Space (0x0 → 0x00ffffffffffffff):
 ┌─────────────────────────────────────────────────────────────┐
 │ VMA 0 — SMALL OBJECTS (≤ 1024 bytes)                        │
 │ Base: 0x0000000100000000                                    │
 │ Dùng cho: biến nhỏ, struct, con trỏ, buffer nhỏ            │
 │ Mỗi VMA có free_region_list riêng → first-fit allocation    │
 ├─────────────────────────────────────────────────────────────┤
 │ VMA 1 — MEDIUM OBJECTS (≤ 4096 bytes, tức ≤ 1 page)        │
 │ Base: 0x0000000200000000                                    │
 │ Dùng cho: mảng vừa, buffer 1-page                           │
 ├─────────────────────────────────────────────────────────────┤
 │ VMA 2 — LARGE OBJECTS (> 4096 bytes)                        │
 │ Base: 0x0000000400000000                                    │
 │ Dùng cho: mảng lớn, DMA source/dest buffer                  │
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
    /* Phân loại MacOS-style theo kích thước: */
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

**Lợi ích thiết kế MacOS-style:**

1. **Giảm phân mảnh nội bộ:** Đối tượng cùng kích thước nằm cùng VMA → ít lãng phí.
2. **Tối ưu cho DMA:** Large objects (VMA 2) thường là DMA buffer. Kernel buffer dùng contiguous allocation (`mm64_map_contiguous()`) để DMA engine có thể truy cập dải RAM liên tục.
3. **Free-list riêng mỗi VMA:** `get_free_vmrg_area()` tìm vùng trống bằng first-fit trong VMA tương ứng → nhanh hơn tìm trong toàn bộ address space.
4. **Không xung đột VMA:** `validate_overlap_vm_area()` kiểm tra không có VMA nào chồng lấn.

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

**Cơ chế chia sẻ Kernel Page Table:**

```c
/* Trong init_mm() cho kernel (caller == NULL): */
mm->pgd = calloc(512, sizeof(addr_t));  /* PGD 512 entry */
addr_t *shared = calloc(512, sizeof(addr_t));
mm->pgd[511] = (uintptr_t) shared;      /* Entry 511 → shared P4D */

/* Trong init_mm() cho user process: */
mm->pgd = calloc(512, sizeof(addr_t));
mm->pgd[511] = caller->krnl->mm->pgd[511];  /* Trỏ đến CÙNG P4D của kernel */
```

→ Mọi process user chia sẻ PGD[511] → cùng kernel page table → thấy cùng kernel data/DMA buffer.

**User space**: PGD[0..255] (địa chỉ < 2^56), riêng cho mỗi process.
**Kernel space**: PGD[256..511] (địa chỉ >= 0xffff800000000000), chia sẻ.

**Copy between user ↔ kernel (`mm_copy_regions()` trong `libmem.c`):**

```c
int mm_copy_regions(struct pcb_t *caller, uint32_t source, uint32_t dest,
                    addr_t offset, addr_t length, int from_user)
{
    /* Kiểm tra mode_bit: src phải = from_user, dst phải = !from_user */
    if (src->mode_bit != from_user || dst->mode_bit == from_user)
        return -EACCES;  /* Từ chối truy cập trái chiều */
    
    /* Kiểm tra vùng DMA pinned */
    region_pinned(caller, src);
    region_pinned(caller, dst);
    
    /* Sao chép từng byte qua mm64_translate + sysbus_cpu_read/write */
    for (i = 0; i < length; i++) {
        access_region(caller, source, offset+i, from_user, 0, &value);  /* Đọc */
        access_region(caller, dest, offset+i, !from_user, 1, &value);   /* Ghi */
    }
}
```

### 4.5 Cấp phát bộ nhớ vật lý (Frame Management)

**File:** `src/mm-memphy.c`

**Cấu trúc:**
```c
struct memphy_struct {
    BYTE *storage;                        /* Mảng byte = RAM vật lý */
    int maxsz;                            /* Kích thước tính bằng byte */
    int rdmflg;                           /* 1 = random access (RAM), 0 = sequential */
    struct framephy_struct *free_fp_list;  /* Danh sách frame rời (sorted by FPN) */
    struct framephy_struct *used_fp_list;  /* Danh sách frame đang dùng */
};

struct framephy_struct {
    addr_t fpn;                      /* Frame Page Number */
    struct mm_struct *owner;         /* Process sở hữu frame */
    struct framephy_struct *fp_next; /* Linked list */
};
```

**Khởi tạo (`init_memphy()`):**
- Cấp phát mảng `storage` với `calloc(size, 1)`.
- Tạo linked list `free_fp_list` với FPN = 0, 1, 2, ..., (size/4096 - 1).

**Cấp phát frame (`MEMPHY_get_freefp()`):**
- Lấy frame đầu tiên từ `free_fp_list`, chuyển sang `used_fp_list`.

**Giải phóng frame (`MEMPHY_put_freefp()`):**
- Tìm frame trong `used_fp_list`, chuyển lại `free_fp_list` (giữ sorted theo FPN).
- Kiểm tra `sysbus_range_pinned()`: nếu frame đang bị DMA dùng → trả `-EBUSY`, không giải phóng.

**Đọc/ghi RAM qua System Bus:**
```c
int MEMPHY_read(struct memphy_struct *mp, addr_t address, BYTE *value)
{
    return sysbus_cpu_read(mp, address, &byte);
    /* sysbus_cpu_read kiểm tra DMA overlap trước khi đọc */
}
```

### 4.6 Contiguous Allocation cho Kernel/DMA (`mm64_map_contiguous()`)

```c
int mm64_map_contiguous(struct pcb_t *caller, addr_t address, addr_t size)
{
    /* 1. Tìm dải frame vật lý liên tục trong free_fp_list */
    for (first = ram->free_fp_list; first != NULL; ...) {
        if (first->fpn != base + run) { base = first->fpn; run = 0; }
        run++;
        if (run == count) break;  /* Tìm thấy dải đủ dài */
    }
    
    /* 2. Reserve tất cả frame trước khi map */
    for (i = 0; i < count; i++)
        MEMPHY_takefp(ram, base + i);
    
    /* 3. Map từng page → frame liên tiếp */
    for (mapped = 0; mapped < count; mapped++)
        pte_set_fpn(mm, (address >> 12) + mapped, base + mapped, caller);
    
    /* 4. Zero-fill vùng vừa map */
    memset(ram->storage + base * 4096, 0, size);
}
```

Dải vật lý liên tục cần thiết vì DMA engine (Verilator) truy cập RAM qua bus address liên tiếp, không hiểu virtual address.

### 4.7 Thống kê bộ nhớ (`print_pgtbl()`)

Khi process kết thúc, hệ thống in:
```
MMU PID 1: translations=XX walk_reads=XX table_bytes=XX
```

- `translations`: Số lần gọi `mm64_translate()` (mỗi lần read/write 1 byte).
- `walk_reads`: Tổng số lần đọc entry trong 5 cấp bảng phân trang.
- `table_bytes`: Tổng kích thước bảng phân trang đã cấp = `table_pages * 4096`.

---

## 5. Module DMA Co-processor – Cơ chế bất đồng bộ

### 5.1 Yêu cầu đề bài

Theo Section 2.3 và Figure 8 (Interrupt-driven I/O) của đề bài:

> CPU khởi tạo yêu cầu → DMA hoạt động **độc lập** → CPU **tiếp tục thực thi** → DMA hoàn tất → **interrupt** → CPU xử lý kết quả.

**Nghiêm cấm:** Dùng synchronization (mutex, semaphore, `pthread_join`) để **block CPU chờ DMA xong**. Điều này biến cơ chế bất đồng bộ thành đồng bộ, vi phạm lý thuyết.

### 5.2 Kiến trúc DMA chi tiết

**Files:** `src/dma.c` (driver), `src/dpi_rtl.cpp` (Verilator wrapper), `src/sys_dma.c` (syscall entry), `src/sysbus.c` (bus arbitration)

```mermaid
flowchart TD
    subgraph USER["User Process (cpu.c)"]
        INST["Instruction: dma_memcpy 2 3 3 4100"]
    end
    
    subgraph SYSCALL["Kernel Syscall Layer"]
        SYS_DMA["sys_dma.c: __sys_dma_memcpy()\n1. Lock mmvm_lock\n2. mm_dma_map_buffers() → VA→bus addr\n3. dma_submit(pid, src_bus, dst_bus, len)\n4. Unlock mmvm_lock"]
    end
    
    subgraph DMA_DRIVER["DMA Driver (dma.c)"]
        SUBMIT["dma_submit()\n1. Lock channel_lock\n2. Kiểm tra state==IDLE\n3. sysbus_dma_reserve(src,dst,len)\n4. state = QUEUED\n5. pthread_cond_signal(worker)\n6. Unlock channel_lock\n7. Return 0 (KHÔNG BLOCK)"]
        
        WORKER["dma_worker() thread\nVòng lặp:\n1. Wait(state==QUEUED)\n2. state = RUNNING\n3. Unlock channel_lock\n4. dpi_rtl_dma_copy(src,dst,len)\n5. Lock channel_lock\n6. state = COMPLETE"]
        
        CALLBACK["dma_done_callback()\nGọi từ Verilator khi ch_done=1\nrequest.interrupts++"]
        SIGNAL["Worker: state=COMPLETE\nunlock channel_lock\nkill(getpid(), SIGUSR1)"]
        TOP["POSIX signal handler\natomic_store(pending, 1)"]
        BOTTOM["CPU bottom half\nranh giới instruction\nhandle_dma_interrupt()"]
    end
    
    subgraph VERILATOR["Verilator RTL (dpi_rtl.cpp)"]
        RTL["Vdma_top (SystemVerilog model)\n1. Reset, load descriptor\n2. Clock loop: tick()\n3. Read 32-bit words từ src\n4. Write 32-bit words vào dst\n5. ch_done=1 khi xong"]
    end
    
    subgraph BUS["System Bus (sysbus.c)"]
        RAM_ACCESS["dpi_bank_read32_legacy()\ndpi_bank_write32_legacy()\nTruy cập RAM qua memory_lock"]
        RESERVE["sysbus_dma_reserve()\nĐánh dấu dải RAM\nCPU truy cập vùng DMA → EBUSY"]
    end
    
    INST --> SYS_DMA
    SYS_DMA --> SUBMIT
    SUBMIT --> WORKER
    WORKER --> RTL
    RTL --> RAM_ACCESS
    RTL --> CALLBACK
    WORKER --> SIGNAL
    SIGNAL --> TOP
    TOP --> BOTTOM
    BOTTOM --> TAKE["dma_take_completion()"]
```

Handler của `SIGUSR1` chỉ đặt cờ atomic: không gọi mutex, `printf` hay cấp phát bộ nhớ. Đây là các thao tác an toàn tối thiểu trong signal handler; tránh gọi `channel_lock` từ handler cũng ngăn deadlock nếu signal ngắt CPU khi đang giữ lock.

### 5.3 State Machine của DMA Channel

```
                dma_submit()                  worker nhận
  ┌─── IDLE ──────────────────→ QUEUED ─────────────────→ RUNNING ───┐
  │                                                                   │
  │    ← dma_take_completion() ←─── COMPLETE ←── worker hoàn tất ←──┘
  │                                      ↑
  │                              dma_done_callback()
  │                              (Verilator ch_done=1)
  └──────────────────────────────────────────────────────────────────┘
```

**Các trạng thái:**

| Trạng thái | Ý nghĩa | Ai chuyển vào | Ai chuyển ra |
|-----------|---------|--------------|-------------|
| `DMA_IDLE` | Channel rảnh, sẵn sàng nhận request | `dma_take_completion()` hoặc init | `dma_submit()` |
| `DMA_QUEUED` | Request đã enqueue, chờ worker xử lý | `dma_submit()` | Worker thread |
| `DMA_RUNNING` | Worker đang chạy Verilator simulation | Worker thread | Worker thread |
| `DMA_COMPLETE` | Transfer hoàn tất, chờ CPU ack | Worker thread | `dma_take_completion()` |

### 5.4 Sequence Diagram đầy đủ

```mermaid
sequenceDiagram
    participant CPU as CPU Thread
    participant SYS as sys_dma.c
    participant DMA as dma.c
    participant BUS as sysbus.c
    participant WRK as Worker Thread
    participant RTL as Verilator RTL

    Note over CPU: Instruction: dma_memcpy 2 3 3 4100

    CPU->>SYS: libmem_dma_memcpy(proc, 2, 3, 3, 4100)
    SYS->>SYS: Lock mmvm_lock
    SYS->>SYS: mm_dma_map_buffers()<br/>Dịch region 2,3 → bus address<br/>Kiểm tra contiguous, resident
    SYS->>DMA: dma_submit(pid=1, src_bus, dst_bus, 4100)
    DMA->>BUS: sysbus_dma_reserve(src, dst, 4100)<br/>Đánh dấu dải RAM cho DMA
    DMA->>DMA: state = QUEUED
    DMA->>WRK: pthread_cond_signal (đánh thức worker)
    DMA-->>SYS: return 0 (thành công, KHÔNG BLOCK)
    SYS->>SYS: Unlock mmvm_lock
    SYS-->>CPU: return 0

    Note over CPU: CPU TIẾP TỤC THỰC THI<br/>các instruction tiếp theo

    CPU->>CPU: write 42 4 0 → ghi byte vào VMA 0
    CPU->>CPU: read 4 0 9 → đọc byte từ VMA 0
    CPU->>CPU: calc → tính toán thuần CPU

    Note over WRK: Worker thread chạy song song
    WRK->>WRK: state = RUNNING, unlock channel_lock
    WRK->>RTL: dpi_rtl_dma_copy(src, dst, 4100)
    
    loop Mỗi 32-bit word
        RTL->>BUS: dpi_bank_read32_legacy(src + i*4)
        BUS-->>RTL: 4 bytes data
        RTL->>BUS: dpi_bank_write32_legacy(dst + i*4, data)
    end
    
    RTL->>DMA: dma_done_callback() — ch_done=1
    DMA->>DMA: request.interrupts++
    RTL-->>WRK: Simulation kết thúc

    WRK->>WRK: Lock channel_lock
    WRK->>BUS: sysbus_dma_release() — bỏ reservation
    WRK->>WRK: state = COMPLETE
    WRK->>WRK: Unlock channel_lock
    WRK->>OS: kill(getpid(), SIGUSR1)
    OS->>OS: Signal handler đặt dma_irq_pending=1

    Note over CPU: Bottom half tại ranh giới instruction
    CPU->>CPU: atomic_exchange(&dma_irq_pending, 0)
    CPU->>CPU: handle_dma_interrupt()
    CPU->>DMA: dma_take_completion(&result)
    DMA-->>CPU: result: status=0, bytes=4100,<br/>interrupts=1, cpu_instructions=3
    CPU->>CPU: In "DMA interrupt: PID 1 status 0 ..."
    Note over DMA: state → IDLE
```

### 5.5 Verilator RTL Integration (`dpi_rtl.cpp`)

Verilator dịch mô hình SystemVerilog `dma_top` sang C++. Wrapper `dpi_rtl.cpp` điều khiển:

```c
int dpi_rtl_dma_copy(uint64_t source, uint64_t dest, uint64_t length)
{
    /* 1. Reset model */
    top->clk = 0; top->rst_n = 0;
    tick(); tick();
    
    /* 2. Load descriptor */
    top->rst_n = 1;
    top->desc_data_0 = source;       /* Source bus address */
    top->desc_data_1 = destination;  /* Dest bus address */
    top->desc_data_2 = length;       /* Byte count */
    top->desc_valid = 1;
    top->ch_enable = 1;
    
    /* 3. Clock loop cho đến khi ch_done hoặc timeout */
    limit = 64 + 32 * (length / 4);  /* Timeout tỉ lệ với data size */
    while (!top->ch_done && !top->ch_error && half_cycles < limit)
        tick();  /* Mỗi tick: clk^=1, eval(), trace() */
    
    /* 4. DPI callback: Verilator gọi dma_done_callback() khi ch_done */
    
    /* 5. Quiesce */
    top->ch_enable = 0; top->rst_n = 0;
    tick(); tick();
}
```

**DPI (Direct Programming Interface):** Verilator model gọi C function `dpi_bank_read32_legacy()` và `dpi_bank_write32_legacy()` trong `sysbus.c` để đọc/ghi RAM. Mỗi lần truy cập 32-bit (4 byte), little-endian.

### 5.6 Chứng minh tính bất đồng bộ

**Test `dma_cpu_tests` (file `tests/dma_cpu_tests.c`):**

Kịch bản: DMA truyền 262,144 bytes (256 KiB). Trong lúc DMA chạy, CPU liên tục thực thi `mm64_translate()` và đếm.

**Kết quả:**
```
DMA transferred: 262,144 bytes
CPU instructions during DMA: 65,496
Independent MMU iterations: 585,539
```

| Chỉ số | Giá trị | Ý nghĩa |
|--------|---------|---------|
| Bytes truyền bởi DMA | 262,144 | DMA hoạt động bình thường |
| CPU instructions song song | **65,496** | CPU KHÔNG bị block, thực thi 65K instruction |
| MMU iterations song song | **585,539** | CPU dịch địa chỉ 585K lần trong lúc DMA chạy |

**So sánh synchronous vs asynchronous:**

```
 ┌─────────────────────────────────────────────────────────────┐
 │  ĐỒNG BỘ (SAI — vi phạm đề bài):                           │
 │                                                             │
 │  CPU: ████████ BLOCK ██████████████████████████████████████  │
 │  DMA:          ▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓  │
 │       sem_wait() ←──── DMA chạy ────→ sem_post()            │
 │  CPU instructions during DMA = 0                            │
 │                                                             │
 ├─────────────────────────────────────────────────────────────┤
 │  BẤT ĐỒNG BỘ (ĐÚNG — bài này):                             │
 │                                                             │
 │  CPU: ░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░ ████   │
 │  DMA:     ▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓↑      │
 │       submit()   CPU tiếp tục chạy 65,496 inst   interrupt  │
 │  CPU instructions during DMA = 65,496                       │
 └─────────────────────────────────────────────────────────────┘
```

### 5.7 Cơ chế đếm CPU instruction song song

```c
/* cpu.c – sau mỗi instruction thành công: */
if (stat == 0) {
    proc->pc++;
    if (ins.opcode != DMA_MEMCPY)
        dma_record_cpu_instruction();  /* Đếm nếu DMA đang RUNNING */
}

/* dma.c – chỉ đếm khi DMA RUNNING và chưa nhận interrupt: */
void dma_record_cpu_instruction(void)
{
    pthread_mutex_lock(&channel_lock);
    if (state == DMA_RUNNING && request.interrupts == 0)
        request.cpu_instructions++;
    pthread_mutex_unlock(&channel_lock);
}
```

### 5.8 DMA address translation (`sys_dma.c`)

```c
int __sys_dma_memcpy(struct krnl_t *krnl, uint32_t pid, struct sc_regs *regs)
{
    pthread_mutex_lock(&mmvm_lock);
    
    /* 1. Dịch source/dest region → bus address (vật lý) */
    status = krnl->dma_map_buffers(krnl, pid,
        (uint32_t)regs->a1,     /* source region ID */
        (uint32_t)regs->a2,     /* dest region ID */
        regs->a3,               /* offset */
        regs->a4,               /* length */
        &source, &destination); /* output: bus addresses */
    
    /* 2. Submit DMA: truyền bus address, không phải VA */
    if (status == 0)
        status = dma_submit(pid, source, destination, regs->a4);
    
    pthread_mutex_unlock(&mmvm_lock);
    return status;
}
```

`mm_dma_map_buffers()` trong `libmem.c` kiểm tra:
- Region tồn tại và có quyền truy cập.
- Vùng vật lý phải **liên tục** (contiguous) vì DMA engine dùng 1 descriptor tuyến tính.
- Vùng phải **resident** trong RAM (không swapped).

---

## 6. Module Synchronization – Đồng bộ hóa tài nguyên

### 6.1 Bảng tài nguyên dùng chung và mutex

| Mutex | File | Dòng | Kiểu | Tài nguyên được bảo vệ |
|-------|------|------|------|------------------------|
| `queue_lock` | `src/sched.c:16` | Static | `pthread_mutex_t` | 140 hàng đợi MLQ `mlq_ready_queue[]`, `running_list`, biến `priority`, `remaining` |
| `mmvm_lock` | `src/libmem.c:16` | Global | `pthread_mutex_t` | Bảng phân trang (PGD→PT), danh sách frame (`free_fp_list`, `used_fp_list`), process registry (`krnl->processes`), symbol table (`symrgtbl[]`), DMA buffer mapping |
| `memory_lock` | `src/sysbus.c:14` | Static | `pthread_mutex_t` | RAM storage array, dải địa chỉ DMA reserved (`dma_source`, `dma_destination`, `dma_length`), bus error flag |
| `channel_lock` | `src/dma.c:18` | Static | `pthread_mutex_t` | DMA descriptor (`request`), trạng thái channel (`state`), cờ `started`/`stopping`/`ready`, condition variable `channel_changed` |
| `timer_lock` | `src/timer.c:15` | Static | `pthread_mutex_t` | Global tick counter (`ticks`), event list, condition variable `changed` |

### 6.2 Phân tích race condition chi tiết

**RC1: Nhiều CPU tranh nhau dispatch process**

```
Nếu KHÔNG có queue_lock:
  CPU 0: empty(mlq[3])? → NO → dequeue → lấy process P1
  CPU 1: empty(mlq[3])? → NO → dequeue → LẤY CÙNG P1 ← BUG!

Với queue_lock:
  CPU 0: lock → dequeue P1 → unlock
  CPU 1: lock → dequeue P2 (hoặc NULL) → unlock    ← ĐÚNG
```

**RC2: Loader thêm process trong khi CPU đang get_proc()**

```
Nếu KHÔNG đồng bộ:
  Loader: add_proc(P5) → enqueue(mlq[2], P5)
  CPU 0:  đang duyệt mlq[2] → size thay đổi giữa chừng ← BUG!

Với queue_lock: Cả add_proc() và get_proc() đều lock → serialized.
```

**RC3: CPU đọc RAM trong vùng DMA destination**

```
Nếu KHÔNG kiểm tra:
  DMA worker: đang ghi RAM[0x1000..0x1FFF]
  CPU 0: sysbus_cpu_read(RAM, 0x1500) → đọc dữ liệu không nhất quán ← BUG!

Với memory_lock + overlaps():
  CPU 0: lock → overlaps(0x1500, 1, dma_dst, dma_len)? → YES → return -EBUSY
  → CPU retry ở slot sau (put_proc → requeue).
```

**RC4: DMA callback cập nhật trạng thái trước khi gửi SIGUSR1**

```
Nếu KHÔNG có channel_lock:
  Worker: request.interrupts++ (đang ghi)
  CPU:    bottom half gọi dma_take_completion() → đọc request → dữ liệu torn read ← BUG!

Với channel_lock:
  Worker: lock → interrupts++ → unlock
  Worker: cập nhật request + state=COMPLETE → unlock → gửi SIGUSR1
  CPU:    handler chỉ đặt cờ; bottom half lock → đọc result → state=IDLE → unlock  ← ĐÚNG
```

Signal handler chỉ dùng atomic store; không gọi `channel_lock`, tránh deadlock nếu signal ngắt một CPU thread đang giữ lock.

**RC5: Free frame đang bị DMA dùng**

```
Nếu KHÔNG kiểm tra:
  Process P1 kết thúc → free_pcb_memph → MEMPHY_put_freefp(frame 42)
  DMA đang đọc frame 42 → data corruption ← BUG!

Với sysbus_range_pinned():
  MEMPHY_put_freefp → sysbus_range_pinned(ram, 42*4096, 4096)?
  → YES (frame 42 nằm trong dải DMA) → return -EBUSY ← ĐÚNG
```

### 6.3 Thứ tự lock (Lock Ordering) chống deadlock

```
queue_lock  →  mmvm_lock  →  memory_lock  →  channel_lock
   (1)            (2)            (3)             (4)
                                                    timer_lock (độc lập)
```

**Quy tắc:**
1. Không bao giờ giữ lock có số thứ tự cao rồi mới lock thứ tự thấp.
2. `timer_lock` hoàn toàn độc lập – chỉ dùng trong `next_slot()` / `current_time()`, không giữ lock nào khác.
3. DMA worker: unlock `channel_lock` TRƯỚC khi chạy Verilator simulation → không giữ lock lâu.
4. `mmvm_lock` bao bọc cả `dma_submit()` trong `sys_dma.c` → đảm bảo region/frame lifetime ổn định từ translation đến reservation.

**Chứng minh không deadlock:**
- Thread A giữ `queue_lock`, cần `mmvm_lock` → OK (1→2).
- Thread B giữ `mmvm_lock`, cần `memory_lock` (qua `sysbus_cpu_read`) → OK (2→3).
- Không thread nào giữ `mmvm_lock` rồi lock `queue_lock` → Không có chu trình → Không deadlock.

### 6.4 Timer – Cơ chế đồng bộ time slot

**File:** `src/timer.c`

```c
/* Timer thread: chờ TẤT CẢ event done → tăng tick → broadcast */
static void *timer_routine(void *unused) {
    for (;;) {
        int waiting = 0, active = 0;
        for (event = events; event; event = event->next) {
            if (!event->id.fsh) {
                active++;
                if (!event->id.done) waiting++;
            }
        }
        if (active == 0) break;        /* Tất cả thread đã detach */
        if (waiting != 0) {
            pthread_cond_wait(&changed, &timer_lock);  /* Chờ */
            continue;
        }
        ticks++;                        /* Tăng time slot */
        printf("Time slot %3lu\n", ticks);
        for (event = events; ...) event->id.done = 0;  /* Reset all */
        pthread_cond_broadcast(&changed);  /* Đánh thức tất cả */
    }
}

/* Mỗi CPU/loader thread gọi khi xong việc trong slot hiện tại: */
void next_slot(struct timer_id_t *id) {
    lock(timer_lock);
    id->done = 1;                 /* Báo "tôi xong rồi" */
    pthread_cond_broadcast(&changed);  /* Đánh thức timer */
    while (ticks == previous)
        pthread_cond_wait(&changed, &timer_lock);  /* Chờ tick mới */
    unlock(timer_lock);
}
```

Cơ chế barrier: Timer chỉ tăng `ticks` khi **tất cả** thread active đã gọi `next_slot()`. Điều này đảm bảo mọi thread tiến cùng nhịp.

---

## 7. Cấu trúc mã nguồn chi tiết

### 7.1 Bảng file nguồn

| File | Dòng | Module | Mô tả |
|------|------|--------|-------|
| `src/os.c` | 406 | Main | Vòng lặp chính: đọc config, tạo thread, main loop CPU, cleanup |
| `src/sched.c` | 131 | Scheduler | MLQ 140 queue, get_proc/put_proc/add_proc, queue_lock |
| `src/queue.c` | 49 | Scheduler | FIFO queue: enqueue/dequeue/purgequeue, mảng cố định 50 |
| `src/cpu.c` | 180 | CPU | Thực thi instruction: calc/alloc/free/read/write/kmalloc/copy/dma_memcpy |
| `src/loader.c` | 117 | Loader | Parse file process, tạo PCB, instruction text |
| `src/timer.c` | 132 | Timer | Barrier-style timer, time slot counting |
| `src/mm64.c` | 501 | Memory | 5-level paging, PTE, translate, alloc_pages, vmap, init_mm, pruning |
| `src/mm-vm.c` | 57 | Memory | VMA: get_vma_by_num, validate_overlap, inc_vma_limit |
| `src/mm-memphy.c` | 170 | Memory | Frame management: init, get_free/put_free, MEMPHY_read/write |
| `src/libmem.c` | 484 | Memory | MM kernel API: alloc/free/read/write, copy_regions, dma_map, PID registry |
| `src/sys_mem.c` | 73 | Syscall | Syscall 17: memory ops, MacOS-style VMA classification |
| `src/sys_dma.c` | 32 | Syscall | Syscall DMA: VA→bus translation + dma_submit |
| `src/syscall.c` | 51 | Syscall | Dispatch table, _syscall() switch |
| `src/libstd.c` | 35 | Syscall | User-space syscall wrapper |
| `src/dma.c` | 234 | DMA | DMA channel driver: submit/worker/callback/completion |
| `src/dpi_rtl.cpp` | 154 | DMA | Verilator C++ wrapper: init/copy/cleanup, tick() |
| `src/sysbus.c` | 270 | Bus | Shared RAM bus: CPU read/write, DMA reserve/release, DPI bank ops |
| `src/mem.c` | 173 | Legacy | Bộ nhớ 32-bit cũ (obsolete, không dùng khi MM64=1) |
| `src/dma_c_testbench.cpp` | — | Test | DMA standalone testbench |

### 7.2 Bảng header

| File | Nội dung chính |
|------|---------------|
| `include/os-cfg.h` | Compile-time flags: MLQ_SCHED, MM_PAGING, MM64, IODUMP |
| `include/os-mm.h` | Struct: mm_struct, vm_area_struct, vm_rg_struct, memphy_struct, framephy_struct |
| `include/common.h` | Struct: pcb_t, krnl_t, inst_t, code_seg_t. Typedef addr_t, BYTE |
| `include/mm.h` | PTE bit masks, page table macros, MM function prototypes |
| `include/mm64.h` | 64-bit paging: 5-level index extraction, page size, kernel base |
| `include/sched.h` | Scheduler API: get_proc, put_proc, add_proc |
| `include/queue.h` | Queue struct, MAX_QUEUE_SIZE=50 |
| `include/dma.h` | DMA API: dma_start/submit/take_completion/done_callback, dma_result struct |
| `include/sysbus.h` | Bus API: bind_ram, cpu_read/write, dma_reserve/release, DPI bank ops |
| `include/cpu.h` | CPU: run() prototype |
| `include/loader.h` | Loader: load()/unload() |
| `include/timer.h` | Timer: timer_id_t, start_timer, next_slot, current_time |
| `include/libmem.h` | Memory syscall ops, mmvm_lock, lib functions |
| `include/syscall.h` | sc_regs struct, _syscall(), SYS_DMA_MEMCPY |

### 7.3 Struct PCB (Process Control Block)

```c
struct pcb_t {
    uint32_t pid;               /* Process ID, gán tự tăng từ 1 */
    uint32_t priority;          /* Priority mặc định (từ file process) */
    char path[100];             /* Đường dẫn file process */
    struct code_seg_t *code;    /* Mảng instruction */
    addr_t regs[10];            /* 10 register, lưu địa chỉ vùng nhớ đã alloc */
    uint32_t pc;                /* Program counter */
    uint32_t prio;              /* Priority runtime (MLQ) */
    struct mm_struct *mm;       /* Bảng phân trang riêng */
    struct krnl_t *krnl;        /* Con trỏ đến kernel */
    struct page_table_t *page_table;  /* Page table cũ (legacy) */
    uint32_t bp;                /* Break pointer (legacy) */
    struct pcb_t *next_process; /* Linked list trong kernel registry */
};
```

### 7.4 Struct Kernel

```c
struct krnl_t {
    struct pcb_t *processes;          /* Linked list tất cả process */
    struct queue_t *ready_queue;      /* Legacy */
    struct queue_t *running_list;     /* Trỏ đến sched.c running_list */
    struct queue_t *mlq_ready_queue;  /* Trỏ đến sched.c mlq_ready_queue[] */
    struct mm_struct *mm;             /* Kernel memory (shared) */
    struct memphy_struct *mram;       /* RAM vật lý */
    struct memphy_struct **mswp;      /* Mảng 4 swap devices */
    struct memphy_struct *active_mswp;/* Swap device đang dùng */
    addr_t *krnl_pgd;                /* Kernel PGD (trỏ vào mm->pgd) */
    
    /* Function pointer: dịch region → bus address cho DMA */
    int (*dma_map_buffers)(...);
};
```

---

## 8. Kết quả kiểm thử

### 8.1 Bảng tổng hợp

| # | Test | Lệnh build | Lệnh chạy | Kết quả |
|---|------|-----------|------------|---------|
| 1 | Build OS | `make os` | — | ✅ PASS |
| 2 | Build DMA testbench | `make dma` | `./dma_testbench` (3 variants) | ✅ PASS |
| 3 | Chạy OS + DMA | — | `./os os_dma` | ✅ DMA interrupt status=0, 4100B |
| 4 | DMA hardware | `make dma-tests` | `./dma_tests` | ✅ PASS (descriptor, endianness) |
| 5 | DMA async proof | `make dma-cpu-tests` | `./dma_cpu_tests` | ✅ 65,496 CPU inst. during DMA |
| 6 | Scheduler | `make runtime-tests` | `./runtime_tests` | ✅ PASS (5 sub-tests) |
| 7 | OS fault handling | `make os-fault-tests` | — | ✅ BUILD success |
| 8 | Python integration | — | `python3 -m unittest discover -s tests -p 'test_*.py' -v` | ✅ 11/11 OK |

### 8.2 Chi tiết `runtime-tests`

| Sub-test | Nội dung | Kết quả |
|----------|---------|---------|
| Queue bounds | enqueue/dequeue tối đa 50 phần tử, kiểm tra overflow | ✅ |
| MLQ weighted dispatch | Process priority 0 được dispatch trước priority 139 | ✅ |
| Round-robin | Cùng priority, dispatch theo FIFO | ✅ |
| Parallel dispatch | 2 CPU thread cùng get_proc(), không duplicate | ✅ |
| Timer restart | Timer tăng slot đúng khi tất cả thread done | ✅ |

### 8.3 Output mẫu: `./os os_dma`

```
Loaded input/proc/dma PID 1 priority 70
CPU 0: Dispatched PID 1 at slot 0
Time slot   1
Time slot   2
CPU 1 stopped
Time slot   3
...
(CPU tiếp tục thực thi: alloc, write, kmalloc, copy_from_user)
...
READ PID 1 region 4 offset 0 value 42
Time slot  ...
(DMA chạy bất đồng bộ trong khi CPU thực thi write 42 + read + calc)
...
DMA interrupt: PID 1 status 0 bytes 4100 callbacks 1 CPU instructions during DMA=3
...
(copy_to_user, read kết quả, free tài nguyên)
...
READ PID 1 region 1 offset 2 value 201
READ PID 1 region 1 offset 3 value 129
READ PID 1 region 1 offset 4095 value 254
READ PID 1 region 1 offset 4096 value 255
READ PID 1 region 1 offset 4102 value 77
READ PID 1 region 1 offset 4103 value 202
CPU 0: Process 1 finished
MMU PID 1: translations=XX walk_reads=XX table_bytes=XX
CPU 0 stopped
```

**Giải thích output:**
1. Process DMA (PID 1) được nạp và dispatch lên CPU 0.
2. CPU 1 dừng ngay vì chỉ có 1 process → không có việc.
3. Process thực hiện: alloc 8KB×2 (user) + kmalloc 8KB×2 (kernel) + alloc 16B.
4. Ghi dữ liệu test vào user region 0 tại các offset: 2→201, 3→129, 4095→254, 4096→255, 4102→77, 4103→202.
5. `copy_from_user`: sao chép 8KB từ user(0) → kernel(2).
6. `dma_memcpy 2 3 3 4100`: DMA truyền 4100 bytes từ kernel(2) → kernel(3), offset 3. **CPU tiếp tục chạy**.
7. `write 42 4 0`: CPU ghi 42 vào region 4 (VMA 0, Small) **trong lúc DMA đang chạy**.
8. `read 4 0 9`: CPU đọc từ region 4 → `READ PID 1 region 4 offset 0 value 42`.
9. DMA hoàn tất → interrupt → `DMA interrupt: PID 1 status 0 bytes 4100 callbacks 1 CPU instructions during DMA=3`.
10. `copy_to_user`: sao chép 8KB từ kernel(3) → user(1).
11. Đọc lại user(1) → xác nhận dữ liệu đã truyền qua DMA đúng: 201, 129, 254, 255, 77, 202.

---

## 9. Hướng dẫn biên dịch và chạy

### 9.1 Yêu cầu hệ thống

| Thành phần | Yêu cầu |
|-----------|---------|
| OS | Linux (Ubuntu 22.04+ khuyến nghị) hoặc WSL2 trên Windows |
| Compiler | GCC (C11), G++ (C++17) |
| Verilator | 5.x trở lên (mô phỏng DMA RTL) |
| GNU Make | 4.x |
| Python 3 | 3.10+ (cho integration tests) |
| pthread | POSIX threads (có sẵn trên Linux) |

### 9.2 Biên dịch

```bash
# Build tất cả: OS binary + DMA testbench
make all
# hoặc:
make os dma

# Build riêng từng thành phần:
make os            # Chỉ build OS binary
make dma           # Chỉ build DMA testbench

# Build và chạy test:
make dma-tests         # DMA hardware descriptor test
make dma-cpu-tests     # DMA async proof test
make runtime-tests     # Scheduler + timer test
make os-fault-tests    # Thread failure handling test

# Clean:
make clean
```

### 9.3 Chạy chương trình

```bash
./os <tên_file_cấu_hình>
```

Tên file là tên file nằm trong thư mục `input/`, **không cần đường dẫn**.

### 9.4 Danh sách file cấu hình

| File | CPUs | Procs | RAM | Swap | Mô tả |
|------|------|-------|-----|------|-------|
| `os_dma` | 2 | 1 | 4 MiB | 0 | Test DMA bất đồng bộ |
| `os_1_singleCPU_mlq_paging` | 1 | 8 | 1 MiB | 16 MiB | 1 CPU, 8 process, full paging |
| `os_1_singleCPU_mlq` | 1 | — | — | — | 1 CPU, MLQ cơ bản |
| `os_0_mlq_paging` | — | — | — | — | Paging cơ bản |
| `os_1_mlq_paging` | — | — | — | — | Multi CPU + paging |
| `os_1_mlq_paging_small_1K` | — | — | 1 KiB | — | Paging với RAM cực nhỏ |
| `os_1_mlq_paging_small_4K` | — | — | 4 KiB | — | Paging với RAM nhỏ |
| `os_2_mlq_paging` | — | — | — | — | Nhiều process |
| `os_2_singleCPU_mlq_paging` | 1 | — | — | — | 1 CPU, nhiều process |
| `os_sc` | — | — | — | — | Syscall test |
| `os_syscall` | — | — | — | — | Syscall list test |

### 9.5 Chạy test suite

```bash
# C test suites (build + chạy):
make dma-tests && ./dma_tests
make dma-cpu-tests && ./dma_cpu_tests
make runtime-tests && ./runtime_tests
make os-fault-tests

# DMA standalone testbench:
./dma_testbench

# Python integration tests:
python3 -m unittest discover -s tests -p 'test_*.py' -v

# Chạy với VCD trace (xem waveform DMA):
DMA_TRACE=dma.vcd ./os os_dma
# Mở file dma.vcd bằng GTKWave để xem tín hiệu phần cứng.
```

---

## 10. Trả lời câu hỏi đề bài (Section 3.3)

### 10.1 Tại sao dùng Paging thay vì Contiguous Allocation?

**Contiguous allocation** yêu cầu mỗi process chiếm vùng RAM vật lý liên tục. Khi process có kích thước khác nhau, RAM bị phân mảnh ngoại (external fragmentation) → vùng trống rải rác, không đủ liên tục cho process mới dù tổng RAM còn thừa.

**Paging** chia RAM thành frame cố định 4 KiB, bất kỳ frame nào cũng dùng được cho bất kỳ page nào → **loại bỏ external fragmentation hoàn toàn**.

Trong bài này, user space dùng paging (frame rời rạc). Chỉ kernel DMA buffer mới cần contiguous (hàm `mm64_map_contiguous()`) vì DMA engine truy cập RAM bus tuyến tính.

### 10.2 Tại sao dùng bảng phân trang nhiều cấp (N-level)?

Với address space 57-bit, bảng phân trang phẳng (1 cấp) cần:

$$\frac{2^{57}}{2^{12}} \times 8 \text{ byte} = 2^{45} \times 8 = 256 \text{ TiB mỗi process}$$

Điều này không khả thi. Bảng **5 cấp** (PGD → P4D → PUD → PMD → PT):
- Mỗi bảng: 512 entry × 8 byte = **4 KiB** (vừa 1 page).
- **Lazy allocation:** Chỉ tạo bảng con khi process thực sự truy cập vùng nhớ đó. Một process nhỏ chỉ cần ~5–10 bảng (20–40 KiB).
- **Pruning:** Hàm `prune_page()` tự động giải phóng bảng con rỗng khi unmap page → tiết kiệm bộ nhớ.

### 10.3 Tại sao kết hợp Segmentation (VMA) + Paging?

- **VMA (Segmentation):** Tổ chức logic – mỗi VMA đại diện cho một nhóm đối tượng (small/medium/large) với thuộc tính riêng (base, free list, permission).
- **Paging:** Cơ chế ánh xạ vật lý – mỗi page trong VMA được ánh xạ độc lập đến frame bất kỳ.
- **Kết hợp:** VMA quản lý policy (đối tượng nào thuộc vùng nào), paging quản lý mechanism (ánh xạ ảo → vật lý).
- **MacOS-style:** Phân nhóm theo kích thước → giảm fragmentation, free-list nhỏ hơn → tìm kiếm nhanh hơn, DMA buffer tập trung → dễ cấp phát contiguous.

### 10.4 Tại sao Syscall dùng PID thay vì con trỏ PCB?

Theo kiến trúc dual-space (user/kernel separation) trong code comment `libstd.c`:

> "The architecture design of dual spaces does not allow direct access between kernelspace and userspace. libstd routines are in userspace with their own PCB struct, vals can be passed through syscall argument but not the PCB struct."

- Truyền con trỏ `pcb_t*` trực tiếp = **lỗ hổng bảo mật**: user có thể giả mạo con trỏ, trỏ vào vùng kernel tùy ý.
- Dùng PID (số nguyên 32-bit): kernel tự tra cứu qua `mm_find_process(kernel, pid)` trong registry → chỉ truy cập process hợp lệ.
- Phù hợp mô hình centralized registry (tương tự NT kernel): user space chỉ biết PID, kernel giữ toàn bộ metadata.

### 10.5 DMA hoạt động bất đồng bộ như thế nào?

1. CPU gọi `dma_submit()` → enqueue request → **return ngay** (không block).
2. DMA worker thread nhận request → chạy Verilator RTL simulation → truy cập RAM qua system bus.
3. CPU **tiếp tục thực thi** instruction khác. Đo được **65,496 instruction** song song.
4. Wrapper nhận cạnh lên `irq` (dùng `ch_done` làm fallback); callback DPI trên cạnh `ch_done` vẫn ghi nhận `request.interrupts`.
5. Worker đánh dấu `state = COMPLETE`, nhả `channel_lock`, rồi gửi `SIGUSR1`.
6. POSIX signal handler (top half) chỉ đặt `dma_irq_pending` bằng atomic store.
7. CPU xử lý cờ ở ranh giới instruction (bottom half): `atomic_exchange()` rồi gọi `handle_dma_interrupt()` → `dma_take_completion()`.

Signal handler chỉ đặt cờ để tuân thủ async-signal-safety; không lấy `channel_lock` vì signal có thể ngắt CPU thread khi thread đó đang giữ lock, gây deadlock.

**Không dùng** `sem_wait()`, `pthread_join()`, hay bất kỳ blocking primitive nào để chờ DMA. Chỉ dùng `channel_lock` để bảo vệ state machine, không để block CPU.

---

## 11. Kết luận

Bài tập lớn đã triển khai thành công Simple OS Simulation với đầy đủ 4 thành phần chính:

**1. Scheduler MLQ:** 140 mức ưu tiên, slot = MAX_PRIO - priority, round-robin trong cùng mức, thread-safe với `queue_lock`. Xử lý process bị block bởi DMA bằng requeue thay vì blocking.

**2. Memory Management MM64:** 5-level paging 64-bit (PGD→P4D→PUD→PMD→PT), page 4 KiB, 16-bit FPN (tối đa 256 MiB RAM). MacOS-style segregated VMA: Small (≤1024B), Medium (≤4096B), Large (>4096B). User/kernel separation qua PGD[511] shared. Lazy allocation + auto-pruning. Contiguous allocation cho DMA kernel buffer.

**3. DMA Co-processor bất đồng bộ:** Verilator RTL model, non-blocking `dma_submit()`, worker thread độc lập; khi `irq`/`ch_done` báo hoàn tất, worker gửi `SIGUSR1`, signal handler đặt cờ và CPU xử lý ở ranh giới instruction. CPU thực thi **65,496 instruction** song song với DMA, không bị block chờ transfer.

**4. Synchronization:** 5 mutex bảo vệ 5 nhóm tài nguyên dùng chung. Lock ordering nhất quán (queue → mm → bus → channel) chống deadlock. Bus arbitration phát hiện xung đột DMA/CPU qua `overlaps()` → trả `-EBUSY` thay vì data corruption. Timer barrier đồng bộ tất cả thread theo time slot.

**Testing:** Hardware testbench (Verilator), unit tests (C), integration tests (C + Python) – tổng cộng 11/11 Python test + 5 runtime sub-test + DMA test suite → tất cả **PASS**.

---

> **Ghi chú:** Toàn bộ số liệu kiểm thử được lấy từ kết quả chạy thực tế trên Ubuntu (WSL2), GCC 15.2.0, Verilator 5.032. Mã nguồn trong thư mục `Sync/`.
