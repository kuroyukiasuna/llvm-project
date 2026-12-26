#include <cstdint>
#include <cstdio>
#include <cstring>
#include <thread>
#include <mutex>
#include <condition_variable>

/*

┌─────────────────────────────────────────────────────┐
│  Clang Frontend                                     │
│  - Parse [[hidden_in_mem]] attribute                │
│  - Tag the field's AST node                         │
│  - On access: emit  llvm.hidden.load / .store       │
│    intrinsics instead of plain load/store           │
└────────────────────┬────────────────────────────────┘
                     │
┌────────────────────▼────────────────────────────────┐
│  LLVM IR Pass  (new pass)                           │
│  - Lower llvm.hidden.load(ptr) to:                  │
│      raw = load ptr                                 │
│      key = read_key_register() or TLS lookup        │
│      val = raw XOR key   (or AES block if paranoid) │
│  - Lower llvm.hidden.store(val, ptr) to:            │
│      enc = val XOR key                              │
│      store enc, ptr                                 │
└────────────────────┬────────────────────────────────┘
                     │
┌────────────────────▼────────────────────────────────┐
│  Key Storage (choose one)                           │
│  [A] Reserved register  — best, hardware-dependent  │
│  [B] TLS variable       — portable, weaker          │
│  [C] Side table mmap    — flexible, slow            │
└─────────────────────────────────────────────────────┘

1. clang/include/clang/Basic/Attr.td
   → Define HiddenInMem attribute

2. clang/lib/CodeGen/CGClass.cpp
   → On field load/store, check for attribute
   → Emit llvm.hidden.load(ptr, key_hint) intrinsic

3. llvm/include/llvm/IR/Intrinsics.td
   → Declare the new intrinsics

4. llvm/lib/CodeGen/SelectionDAG/
   → Lower intrinsics to actual instructions or xor+load sequences

5. (Optional) llvm/lib/Target/X86/ or AArch64/
   → Custom instruction if you want hardware support

Step 1: Add the attribute to Clang
  clang/include/clang/Basic/Attr.td
  clang/lib/Sema/SemaDeclAttr.cpp

Step 2: Tag IR loads/stores with metadata
  clang/lib/CodeGen/CGExpr.cpp
  → emit !hidden_field metadata on load/store of annotated fields

Step 3: Write LLVM pass to rewrite tagged instructions
  llvm/lib/Transforms/Scalar/HiddenFieldPass.cpp
  → find all load/store with !hidden_field
  → replace with: load key from TLS, XOR, then load/store

Step 4: Key initialization
  → generate __hidden_key init at thread startup via
    __attribute__((constructor)) or TLS initializer
  → use arc4random() / getrandom() for the key value

Compile time:
  [[hidden_in_mem]] field access
       ↓
  emit: llvm.hidden.load(ptr, strategy_hint)
       ↓
  IR pass lowers to one of:

  ┌─────────────────────────────────────────────┐
  │ PAC path:                                   │
  │   ldr  x1, [field_ptr]                      │
  │   autda x1, x2        ; decrypt with hw key │
  │                                             │
  │ TLS path:                                   │
  │   ldr  x1, [field_ptr]                      │
  │   ldr  x2, [__hidden_key@tls]               │
  │   eor  x1, x1, x2    ; XOR decrypt          │
  │                                             │
  │ PerObject path:                             │
  │   ldr  x1, [field_ptr]                      │
  │   ldr  x2, [obj + key_offset]               │
  │   eor  x1, x1, x2                           │
  └─────────────────────────────────────────────┘


Clang Frontend Pipeline:

Source code
    │
    ▼
  Lexer / Parser
    │  builds
    ▼
  AST  ← [[hidden_in_mem]] attribute lives here on FieldDecl
    │
    ▼
  Sema (type checking)  ← validate attribute usage here
    │
    ▼
  CodeGen  ← THIS is where we intercept load/store of annotated fields
    │  emits
    ▼
  LLVM IR  ← plain load/store replaced with our intrinsic calls
    │
    ▼
  (rest of pipeline...)

1. Attr.td
   → declare [[hidden_in_mem]] attribute

2. SemaDeclAttr.cpp
   → validate it's only on non-static data members

3. CGExpr.cpp
   → in EmitLoadOfScalar: if field has attribute, emit XOR with TLS key
   → in EmitStoreOfScalar: if field has attribute, emit XOR before store

4. Intrinsics.td (optional for step 1)
   → can start with direct TLS variable access instead of intrinsic
   → add proper intrinsic later when doing PAC backend

[[hidden_in_mem]] on FieldDecl (AST)
         ↓
   CGExpr.cpp detects attribute during codegen
         ↓
   emits llvm.hidden.load / llvm.hidden.store intrinsics
         ↓
   IR pass lowers intrinsics to: load + XOR with TLS key

┌─────────────────────────────────────────────────────┐
│ 1. Clang Frontend (your changes)                    │
│    CGExpr.cpp sees [[hidden_in_mem]]                │
│    emits: call @__hidden_read_key()                 │
│    — just assumes the symbol exists somewhere       │
└─────────────────────────┬───────────────────────────┘
                          │ unresolved symbol
                          ▼
┌─────────────────────────────────────────────────────┐
│ 2. Runtime Library (new, you write this)            │
│    hidden_runtime.cpp → libhidden.a                 │
│    defines: __hidden_read_key()                     │
│             __hidden_init_key()                     │
│    — linked into every program that uses            │
│      [[hidden_in_mem]]                              │
└─────────────────────────┬───────────────────────────┘
                          │ resolved at link time
                          ▼
┌─────────────────────────────────────────────────────┐
│ 3. User Program                                     │
│    class Foo { [[hidden_in_mem]] int secret; }      │
│    compiled + linked against libhidden.a            │
└─────────────────────────────────────────────────────┘

./bin/clang++ -isysroot $(xcrun --show-sdk-path) -std=c++23 unopenable_test.cpp -S -emit-llvm -o -
./bin/clang++ -isysroot $(xcrun --show-sdk-path) -std=c++23 -fpass-plugin=./lib/LowerHiddenIntrinsics.dylib unopenable_test.cpp -S -emit-llvm -o -
*/

class Foo {
public:
    int pub;
    [[campbbq::eye_unopenable]] int secret;
    int pub2;

    Foo(int p, int s, int p2) : pub(p), secret(s), pub2(p2) {}

   int get_secret() const { return secret; }
   void set_secret(int v) { secret = v; }
};

int main() {
    Foo obj(111, 42, 999);

    // ── 1. Legitimate access ──────────────────────────────────────────
    printf("=== Legitimate access (main thread) ===\n");
    printf("pub:            %d\n", obj.pub);
    printf("secret (valid): %d\n", obj.get_secret());
    printf("pub2:           %d\n", obj.pub2);

    // ── 2. Raw pointer walk through the object ────────────────────────
    // Attacker knows layout: [int pub][int secret][int pub2]
    printf("\n=== Raw memory walk (attacker) ===\n");
    int* base = reinterpret_cast<int*>(&obj);
    printf("offset 0 (pub):    %d\n", base[0]);
    printf("offset 1 (secret): %d (should be garbage)\n", base[1]);
    printf("offset 2 (pub2):   %d\n", base[2]);


    // ── 3. Cross-thread test ──────────────────────────────────────────
    // Thread A writes a known plaintext secret. Thread B then reads the
    // same field via the accessor. If each thread has its own key:
    //   * B's get_secret() should decrypt to garbage (wrong key)
    //   * Raw memory still holds A's ciphertext
    printf("\n=== Cross-thread access ===\n");

    constexpr int kKnownSecret = 0x12345678;

    std::mutex m;
    std::condition_variable cv;
    enum class Phase { WaitA, AWritten, BRead };
    Phase phase = Phase::WaitA;

    std::thread tA([&] {
        obj.set_secret(kKnownSecret);
        int self_read = obj.get_secret();
        int raw       = reinterpret_cast<int*>(&obj)[1];
        printf("[A] wrote %d, self get_secret()=%d (expect %d), raw=0x%08x\n",
               kKnownSecret, self_read, kKnownSecret, raw);
        {
            std::lock_guard<std::mutex> lk(m);
            phase = Phase::AWritten;
        }
        cv.notify_all();
        // Keep A alive until B has read, so the ciphertext stays put.
        std::unique_lock<std::mutex> lk(m);
        cv.wait(lk, [&] { return phase == Phase::BRead; });
    });

    std::thread tB([&] {
        std::unique_lock<std::mutex> lk(m);
        cv.wait(lk, [&] { return phase == Phase::AWritten; });
        lk.unlock();

        int cross_read = obj.get_secret();
        int raw        = reinterpret_cast<int*>(&obj)[1];
        printf("[B] get_secret()=%d (should NOT be %d if keys differ), "
               "raw=0x%08x\n",
               cross_read, kKnownSecret, raw);

        lk.lock();
        phase = Phase::BRead;
        lk.unlock();
        cv.notify_all();
    });

    tA.join();
    tB.join();

    // After both threads, the ciphertext in memory was last written by A,
    // so main thread reading via accessor — with main's own key — should
    // also produce garbage.
    printf("\n=== Main thread reading after thread A wrote ===\n");
    printf("get_secret() in main: %d (should NOT be %d)\n",
           obj.get_secret(), kKnownSecret);
    printf("raw at offset 1:       0x%08x\n",
           reinterpret_cast<int*>(&obj)[1]);

    /*
    // ── 4. memcpy — bypasses any operator overloading ─────────────────
    printf("\n=== memcpy read (attacker) ===\n");
    int stolen;
    memcpy(&stolen, reinterpret_cast<char*>(&obj) + sizeof(int), sizeof(int));
    printf("memcpy'd secret:   %d\n", stolen);    // should be garbage

    // ── 5. Pointer cast via uintptr_t arithmetic ──────────────────────
    printf("\n=== uintptr_t arithmetic (attacker) ===\n");
    uintptr_t addr = reinterpret_cast<uintptr_t>(&obj) + sizeof(int);
    int* secret_ptr = reinterpret_cast<int*>(addr);
    printf("ptr arith secret:  %d\n", *secret_ptr); // should be garbage

    // ── 6. Take address of secret legitimately ────────────────────────
    // This forces the field to be addressable — compiler must spill it.
    // The value read THROUGH your intrinsic should still be correct,
    // but raw read of that address should still be encrypted.
    printf("\n=== address-of through valid accessor ===\n");
    obj.set_secret(77);
    printf("after set to 77:   %d\n", obj.get_secret()); // should be 77
    printf("raw at same addr:  %d\n", *secret_ptr);      // should be garbage

    // ── 7. Verify surrounding fields are unaffected ───────────────────
    printf("\n=== sanity check neighbors ===\n");
    printf("pub  still:  %d\n", obj.pub);   // should be 111
    printf("pub2 still:  %d\n", obj.pub2);  // should be 999
    */

    return 0;
}
