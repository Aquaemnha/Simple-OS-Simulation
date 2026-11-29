# Simple OS (ENGLISH BELOW)

## Kiến Trúc Tổng Quan (Architecture Overview)
Dự án mô phỏng hệ điều hành đa nhiệm hỗ trợ kiến trúc Multi-CPU (tối đa 50 CPU chạy đồng thời bằng `pthread`), lập lịch đa cấp MLQ (Multi-Level Queue), không gian địa chỉ 64-bit với phân trang 5 cấp (MM64), và co-processor DMA bất đồng bộ tích hợp với mô hình Verilator phần cứng.

## Thiết Kế Vùng Nhớ Phân Loại Theo MacOS (Section 2.2.1)
Hệ thống dùng ba VMA trong user space, phân theo kích thước cấp phát.
- **Small Region (VMA 0)**: Dành cho các đối tượng dữ liệu nhỏ ($\le 1024$ bytes).
- **Medium Region (VMA 1)**: Dành cho các khối dữ liệu kích thước trung bình ($1025 - 4096$ bytes).
- **Large Region (VMA 2)**: Dành cho các khối dữ liệu kích thước lớn ($> 4096$ bytes).
- **Kernel Region**: Tách biệt hoàn toàn ở không gian địa chỉ cao (`MM64_KERNEL_BASE = 0xffff800000000000`), bảo vệ nghiêm ngặt quyền truy cập từ User Space thông qua các syscall kiểm tra phân quyền (`copy_from_user`, `copy_to_user`).

## Cơ Chế Tương Tác Bất Đồng Bộ Của DMA Co-Processor (Section 2.3)
- **Non-blocking Dispatch**: Lệnh `dma_submit` chỉ nạp yêu cầu (PID, source, destination, length), dành trước bus RAM và báo hiệu cho DMA worker thread chạy ngầm, ngay lập tức trả về cho CPU tiếp tục thực thi các chỉ lệnh tiếp theo mà **không block CPU**.
- **CPU Độc Lập Thực Thi**: CPU có thể tiếp tục chạy lệnh độc lập trong lúc DMA truyền. Bộ đếm ghi số lệnh hoàn thành trong khoảng đó.
- **Interrupt Handling**: Khi model báo `ch_done`, DMA worker lưu kết quả rồi gọi cơ chế thông báo đã đăng ký. OS dùng `SIGUSR1` để đặt cờ. CPU xử lý kết quả giữa hai lệnh. Testbench độc lập lấy kết quả trực tiếp từ driver.

## Cơ Chế Đồng Bộ & Phòng Ngừa Race Condition (Multi-CPU Synchronization)
Toàn bộ các tài nguyên dùng chung trong hệ thống được bảo vệ bằng các khóa độc lập:
- `queue_lock`: Đồng bộ truy cập hàng đợi MLQ khi nhiều CPU đồng thời lấy (`get_proc`) hoặc trả (`put_proc`) process.
- `mmvm_lock`: Bảo vệ toàn vẹn bảng phân trang 5 cấp, bảng process registry, danh sách khung trang (`free_fp_list`, `used_fp_list`).
- `memory_lock`: Bảo vệ quyền truy cập đọc/ghi vật lý vào RAM bus và các dải địa chỉ vật lý đang dành riêng cho DMA, chống xung đột giữa CPU bus và DMA bus.
- `channel_lock`: Quản lý vòng đời trạng thái kênh DMA (`DMA_IDLE`, `DMA_QUEUED`, `DMA_RUNNING`, `DMA_COMPLETE`) giữa CPU thread và DMA worker thread.
- Đường gửi DMA lấy khóa theo thứ tự `mmvm_lock → channel_lock → memory_lock`.

## Hướng Dẫn Biên Dịch & Chạy Kiểm Thử
- **Biên dịch hệ điều hành và DMA testbench**:
  ```sh
  make os dma
  ```
- **Chạy toàn bộ test suite (Python Unittest & C Testbench)**:
  ```sh
  python3 -m unittest discover -s tests -p 'test_*.py' -v
  make dma-tests dma-cpu-tests runtime-tests
  ```
- **Chạy mô phỏng hệ điều hành với cấu hình mẫu**:
  ```sh
  ./os sched_0
  ./os os_sc
  ./os os_dma
  ./os os_stress_concurrency
  ```
  Các file `.output` trong `output/` là trace tham chiếu từ phiên bản starter;
  thứ tự chạy đa CPU và địa chỉ bảng trang có thể khác ở phiên bản hiện tại.

# README.md
Operating system simulator for CO2018, HK261, based on the supplied
`hk261_ossim_demacOprx` starter. The DMA driver runs the provided Verilator
model on a pthread and shares simulated RAM with CPU memory accesses.

## Build

Requires GNU make, GCC/G++, pthread, a POSIX shell and Verilator 5.020
runtime headers and sources. C uses GNU C11; C++ uses C++17.

Build on Linux or WSL2. Set `VERILATOR_ROOT` if the Verilator runtime is
installed outside `/usr/share/verilator`.

```sh
make os dma
./os os_dma
./dma_testbench
./dma_testbench 1 8193 4
./dma_testbench 0 1048572 4
```

## Tests

```sh
make dma-tests dma-cpu-tests runtime-tests os-fault-tests
python3 -m unittest discover -s tests -p 'test_*.py' -v
```

The CPU test uses the five-level MM64 page tables, PID registry and syscall
path. It checks process isolation, user/kernel permissions, contiguous DMA
spans, RAM exhaustion and CPU progress before the real model reports completion.
The OS tests run process files on one or more CPUs, check copied bytes and
completion counts, and inject thread-creation failures. `os_fault_tests` is a
separate test executable. Section 8 of [REPORT.md](REPORT.md) lists the
observed results for each supplied input configuration.

## DMA demo

`input/proc/dma` copies a user buffer into kernel memory, submits
`dma_memcpy 2 3 3 4100`, performs independent memory operations, then copies
the result back to user memory. The expected destination values are 129, 254,
255 and 77 at offsets 3, 4095, 4096 and 4102. The guard bytes at offsets 2
and 4103 stay zero. Completion reports status 0, 4100 bytes and one callback.

CPU instructions during DMA are counted from worker execution until the
model's `ch_done` callback. This count varies with host scheduling. The
supplied model keeps its `irq` output low. The OS registration converts
`ch_done` into `SIGUSR1`. Its handler sets the pending flag, and the CPU
handles the retained completion between instructions.

To record the model signals, run `DMA_TRACE=dma.vcd ./os os_dma`.

## Current limits

- One DMA channel and one retained completion. A busy instruction is retried
  without advancing its program counter; independent processes can run.
- Transfers require nonoverlapping, resident, physically contiguous spans.
  Positive byte lengths, partial words and unaligned addresses are supported.
  DMA buffers stay pinned until the engine stops accessing them.
- MM64 uses 4 KiB pages and a 16-bit frame field, supporting up to 256 MiB of
  mapped RAM. Missing/swapped pages and RAM exhaustion return errors; page
  replacement is not implemented. Configurations in the legacy three-field
  header format default to 4 MiB of RAM. Configured RAM may be smaller than a
  page, but cannot satisfy allocations. Kernel virtual holes are not reused.
- Configurations support up to 50 CPUs and 50 processes. Processes are loaded
  by arrival time, preserving input order for ties; runtime priority comes from
  the configuration file.

MMU output reports actual translation calls, page-table entry reads and
currently allocated table bytes. Kernel table storage is shared; per-process
table bytes exclude that shared branch. These are simulator counters, not
hardware cache-miss or timing measurements.

## License

See [LICENSE](LICENSE) for the course's educational-use terms and
[README.course.md](README.course.md) for the original starter instructions.