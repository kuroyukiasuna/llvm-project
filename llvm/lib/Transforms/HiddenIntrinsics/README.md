# campbbq::eye_unopenable — Encrypted Class Members

**Author: ALICE**

**Copyright: Hoshimi Inc.**

A Clang/LLVM extension that encrypts annotated class fields in memory.
Raw memory reads (pointer arithmetic, buffer overreads, memory scans) return
encrypted garbage. Only compiler-generated access paths decrypt correctly.

---

## Threat Model

**Protects against:**
- Offset-based raw pointer reads (`*(base + 1)`)
- `memcpy` / `reinterpret_cast` reads
- `uintptr_t` arithmetic
- Post-mortem core dump analysis
- Cross-thread raw memory scans

**Does not protect against:**
- Attacker with arbitrary code execution in the same process
- Reflection-style raw memory access that bypasses compiler instrumentation
- Known-plaintext attacks (TLS backend only — see below)

---

## Architecture Overview

```
Source Code
    │  [[campbbq::eye_unopenable]] int secret;
    ▼
┌─────────────────────────────────────────────────────┐
│  Clang Frontend                                     │
│  clang/include/clang/Basic/Attr.td                  │
│    → defines EyeUnopenable attribute                │
│  clang/lib/Sema/SemaDeclAttr.cpp                    │
│    → validates on NonBitField only                  │
│  clang/lib/CodeGen/CGExpr.cpp                       │
│    → EmitHiddenLoad / EmitHiddenStore               │
│    → emits llvm.hidden.load / llvm.hidden.store     │
│      instead of plain load/store                    │
└────────────────────┬────────────────────────────────┘
                     │ LLVM IR with hidden intrinsics
                     ▼
┌─────────────────────────────────────────────────────┐
│  IR Pass: LowerHiddenIntrinsics                     │
│  llvm/lib/Transforms/Scalar/LowerHiddenIntrinsics   │
│                                                     │
│  AArch64 (PACGA backend):                           │
│    load:  enc = load ptr                            │
│           ks  = PACGA(0, field_addr)  ← hw key      │
│           val = enc XOR ks[63:32]                   │
│                                                     │
│    store: ks  = PACGA(0, field_addr)  ← hw key      │
│           enc = val XOR ks[63:32]                   │
│           store enc, ptr                            │
│                                                     │
│  x86 / fallback (TLS backend):                      │
│    load:  enc = load ptr                            │
│           key = __hidden_read_key()   ← TLS var     │
│           val = enc XOR key                         │
│                                                     │
│    store: key = __hidden_read_key()   ← TLS var     │
│           enc = val XOR key                         │
│           store enc, ptr                            │
└────────────────────┬────────────────────────────────┘
                     │ plain IR (load/xor/store)
                     ▼
┌─────────────────────────────────────────────────────┐
│  Standard LLVM Backend                              │
│  SelectionDAG → MachineInstr → Assembly             │
│  (unchanged — no modifications needed)              │
└─────────────────────────────────────────────────────┘
```

---

## Key Storage Backends

### Backend 1: PACGA (AArch64)

Uses the ARM Pointer Authentication Generic Auth instruction.
The `APGAKey_EL1` hardware register is set by the OS at process start
and is never accessible from userspace — it never appears in any register
or memory location visible to an attacker.

```
APGAKey_EL1 (hardware register, EL1 only)
      │
      │  PACGA instruction (EL0 — no privilege needed)
      ▼
keystream = PACGA(0, field_address)   ← deterministic per field per process
encrypted = plaintext XOR keystream[63:32]
```

Properties:
- Key never in addressable memory
- Per-field keystream (different address → different keystream)
- Different keystream per process run (OS randomizes APGAKey at startup)
- No kernel module required
- No elevated privileges required

**Kernel Module**: there used to be an idea to access pacga with a kernel module, this idea has been discarded

### Backend 2: TLS (portable fallback)

Uses a `thread_local` variable as the key. Works on any platform.

```
__thread uint64_t __hidden_field_key;   ← lives in TLS segment
```

Properties:
- Portable (x86, AArch64, any platform)
- Key is in addressable memory (TLS segment)
- Vulnerable to known-plaintext attacks
- Suitable for development and non-AArch64 targets

---

## Runtime Library

Located at `compiler-rt/lib/alice/hidden_encrypt_key.cpp`.

For the TLS backend only — the PACGA backend emits everything inline
with no runtime calls.

```cpp
__thread uint64_t __hidden_field_key = 0;

extern "C" uint64_t __hidden_read_key() {
    if (__builtin_expect(__hidden_field_key == 0, 0))
        __hidden_init_key();   // lazy init — safe after full libc startup
    return __hidden_field_key;
}
```

Key initialization uses `arc4random_buf` (macOS) or `getrandom` (Linux).
Each thread gets its own independent key — cross-thread raw reads get
a different XOR result, not the plaintext.

---

## Generated Assembly (AArch64, PACGA backend)

### Store (constructor)
```asm
ldur  w9, [x29, #-16]    ; w9 = plaintext value
add   x11, x8, #4        ; x11 = &secret (field address)
mov   x10, xzr           ; x10 = 0 (fixed input)
pacga x10, x10, x11      ; x10 = PACGA(0, &secret) — key stays in hardware
eor   w9, w9, w10        ; w9 = plaintext XOR keystream[63:32]
str   w9, [x8, #4]       ; store encrypted value
```

### Load (getter)
```asm
ldr   w8, [x8, #4]       ; w8 = encrypted value from memory
add   x10, x8, #4        ; x10 = &secret
mov   x9, xzr
pacga x9, x9, x10        ; x9 = PACGA(0, &secret) — same keystream
eor   w0, w8, w9         ; w0 = encrypted XOR keystream = plaintext
ret
```

Four instructions per access. Zero function call overhead.
Identical to hand-written assembly.

---

## File Map

```
llvm-project/
├── clang/
│   ├── include/clang/Basic/
│   │   └── Attr.td                      ← attribute definition
│   └── lib/CodeGen/
│       └── CGExpr.cpp                   ← intrinsic emission on field access
├── llvm/
│   ├── include/llvm/IR/
│   │   └── Intrinsics.td                ← llvm.hidden.load / .store declaration
│   └── lib/Transforms/Scalar/
│       └── LowerHiddenIntrinsics.cpp    ← IR pass (PACGA or TLS lowering)
└── compiler-rt/lib/alice/
    └── hidden_encrypt_key.cpp           ← TLS runtime library
```

---

## Build Instructions

### Prerequisites

**macOS (M-series):**
```bash
brew install cmake ninja python3
xcode-select --install
```

**Linux AArch64 (Ubuntu 24.04):**
```bash
sudo apt update
sudo apt install -y clang clang++ lld cmake ninja-build git python3 \
                   gcc g++ linux-headers-$(uname -r)
```

---

### Build LLVM/Clang (macOS)

```bash
git clone https://github.com/your-fork/llvm-project-alice
cd llvm-project-alice

cmake -G Ninja -S llvm -B build \
  -DLLVM_TARGETS_TO_BUILD="AArch64;X86" \
  -DLLVM_ENABLE_PROJECTS="clang" \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DLLVM_ENABLE_ASSERTIONS=ON \
  -DLLVM_USE_LINKER=lld \
  -DCMAKE_C_COMPILER=clang \
  -DCMAKE_CXX_COMPILER=clang++

ninja -C build clang -j$(sysctl -n hw.logicalcpu)
```

### Build LLVM/Clang (Linux AArch64 VM)

```bash
# Source on 9P mount, build locally for speed
cmake -G Ninja \
  -S /mnt/llvm-project/llvm \
  -B ~/llvm-build-arm64 \
  -DLLVM_TARGETS_TO_BUILD="AArch64" \
  -DLLVM_ENABLE_PROJECTS="clang" \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DLLVM_ENABLE_ASSERTIONS=ON \
  -DCMAKE_C_COMPILER=clang \
  -DCMAKE_CXX_COMPILER=clang++ \
  -DLLVM_USE_LINKER=lld

ninja -C ~/llvm-build-arm64 clang -j$(nproc)
```

---

### Build the IR Pass

The pass auto-detects AArch64, user should toggle PACGA via:

```
cmake ../llvm -DCMAKE_CXX_FLAGS="-DUSE_PACGA"
cmake ../llvm -UCMAKE_CXX_FLAGS
```

```bash
# macOS
ninja -C build LowerHiddenIntrinsics
# produces: build/lib/LowerHiddenIntrinsics.dylib

# Linux AArch64
ninja -C ~/llvm-build-arm64 LowerHiddenIntrinsics
# produces: ~/llvm-build-arm64/lib/LowerHiddenIntrinsics.so
```

---

### Build the Runtime Library (TLS backend only)

```bash
# macOS
./build/bin/clang++ \
  -std=c++23 \
  -isysroot $(xcrun --show-sdk-path) \
  -c compiler-rt/lib/alice/hidden_encrypt_key.cpp \
  -o hidden_runtime.o

# Linux AArch64
./bin/clang++ \
  -std=c++23 \
  -c /mnt/llvm-project/compiler-rt/lib/alice/hidden_encrypt_key.cpp \
  -o hidden_runtime.o
```

---

## Compile a Program

### macOS — PACGA backend (recommended)

```bash
./build/bin/clang++ \
  -std=c++23 \
  -march=armv8-a+pauth \
  -isysroot $(xcrun --show-sdk-path) \
  -fpass-plugin=./build/lib/LowerHiddenIntrinsics.dylib \
  your_program.cpp hidden_runtime.o \ # runtime library is not mandatory in this approach
  -o your_program
```

### Linux AArch64 — PACGA backend

```bash
./bin/clang++ \
  -std=c++23 \
  -march=armv8-a+pauth \
  -fpass-plugin=./lib/LowerHiddenIntrinsics.so \
  your_program.cpp hidden_runtime.o \
  -o your_program
```

### x86 — TLS backend (development / non-AArch64)

```bash
./build/bin/clang++ \
  -std=c++23 \
  -isysroot $(xcrun --show-sdk-path) \
  -fpass-plugin=./build/lib/LowerHiddenIntrinsics.dylib \
  your_program.cpp hidden_runtime.o \
  -o your_program
```

---

## Inspect the IR

### Before the pass (verify intrinsics are emitted)

```bash
./build/bin/clang++ \
  -std=c++23 -march=armv8-a+pauth \
  -isysroot $(xcrun --show-sdk-path) \
  -emit-llvm -S \
  your_program.cpp -o before_pass.ll

grep "llvm.hidden" before_pass.ll
# expect: @llvm.hidden.load.i32.p0 and @llvm.hidden.store.i32.p0
```

### After the pass (verify PACGA/TLS lowering)

```bash
./build/bin/clang++ \
  -std=c++23 -march=armv8-a+pauth \
  -isysroot $(xcrun --show-sdk-path) \
  -fpass-plugin=./build/lib/LowerHiddenIntrinsics.dylib \
  -emit-llvm -S \
  your_program.cpp -o after_pass.ll

grep -E "pacga|hidden.enc|hidden.ks|hidden.val" after_pass.ll
# expect: pacga inline asm + xor sequence, no llvm.hidden.* calls
```

### Final assembly

```bash
./build/bin/clang++ \
  -std=c++23 -march=armv8-a+pauth \
  -isysroot $(xcrun --show-sdk-path) \
  -fpass-plugin=./build/lib/LowerHiddenIntrinsics.dylib \
  -S \
  your_program.cpp -o output.s

grep -A10 "pacga\|secret" output.s
```

---

## Usage

```cpp
#include <cstdint>

class BankAccount {
public:
    int account_id;

    // Field is encrypted in memory — raw reads return garbage
    [[campbbq::eye_unopenable]] uint64_t balance;

    int owner_id;

    BankAccount(int id, uint64_t bal, int owner)
        : account_id(id), balance(bal), owner_id(owner) {}

    uint64_t get_balance() const { return balance; }
    void set_balance(uint64_t v) { balance = v; }
};
```

**Rules:**
- Only on non-static, non-bitfield data members
- All legitimate access (through member functions) is transparent — no API changes
- Raw pointer reads, `memcpy`, and `reinterpret_cast` return encrypted bytes

---

## Roadmap

| Phase | Status | Description |
|---|---|---|
| 1 | ✅ Complete | Clang attribute + IR intrinsics + TLS backend |
| 2 | ✅ Complete | AArch64 PACGA inline backend, key never in memory |
| 3 | 🔲 Future | Kernel module to expose APDAKey for stronger cipher |
| 4 | 🔲 Future | AES-NI backend for x86 (replace XOR with block cipher) |
| 5 | 🔲 Future | Auto-link runtime via Clang driver (like `-fsanitize`) |