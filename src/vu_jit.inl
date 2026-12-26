// VU1 recompiler (x64). Included by vu.cpp, inside its unnamed namespace, after Core.
//
// The structure follows PCSX2's microVU (design only, no code taken):
//  - stalls, the cycle at which Q / P / MAC / clip flags become visible and the integer branch hazard are all
//    worked out while compiling. The pipeline state at the start of a block is part of the block's identity;
//  - compiled blocks belong to one image of micro memory. Games swap between a few microprograms, so every
//    image keeps its own blocks and going back to it compiles nothing;
//  - MAC / status flags are only produced when something can read them (the flag hack Core already does).
// Results must be bit for bit those of the interpreter (tests/vu_diff.cpp checks it). Anything unusual (a branch
// in a delay slot, an unknown opcode, a runaway program) is handed back to the interpreter.
// Guest registers stay in VuRegs (no register allocation).

constexpr size_t VJ_CODE = 32u << 20, VJ_ROOM = 512u << 10;
constexpr u32 VJ_MAX_PAIRS = 64, VJ_MAX_PROGRAMS = 256;

// What the pipeline still holds when a block starts, relative to the current cycle
struct VjState {
    u8 vf[32][4]; u8 vi[16];
    u8 nf; struct F { u8 rel, clip; } f[8];   // flag instances in flight, oldest first; values in jf.slot[0..nf)
    u8 q, p;                                  // 0: nothing pending, else cycles left + 1
    u8 old_reg, kick;
};
struct VjBlock;
struct VjExit { u32 pc; bool end, indirect, bail; VjState state; u8* patch; VjBlock* to; };
struct VjBlock { u32 pc; VjState state; const u8* code; bool interpret; };
struct VjProgram {
    bool hack, flags; std::vector<u8> image;
    std::vector<VjBlock*> at[2048];
    std::deque<VjBlock> blocks;
    std::deque<VjExit> exits;
    std::deque<VuPair> pairs;                  // decoded pairs the generated code hands to the interpreter
};

alignas(16) const u32 VJ_CONST[][4] = {
#define VJ4(x) {x, x, x, x}
    VJ4(0x7F7FFFFF), VJ4(0xFF7FFFFF), VJ4(0x7F800000), VJ4(0x7FFFFFFF), VJ4(0),
    VJ4(0x00800000), VJ4(0x80000000), VJ4(0x4F000000), VJ4(0x007FFFFF),
    VJ4(0x3F800000), VJ4(0x3D800000), VJ4(0x39800000), VJ4(0x38000000),   // ITOF 1, 1/16, 1/4096, 1/32768
    VJ4(0x3F800000), VJ4(0x41800000), VJ4(0x45800000), VJ4(0x47000000),   // FTOI 1, 16, 4096, 32768
#undef VJ4
};
enum { K_MAXPOS, K_MAXNEG, K_EXP, K_ABS, K_ZERO, K_MINN, K_SIGN, K_2P31, K_MANT, K_ITOF, K_FTOI = K_ITOF + 4 };

struct VuJit {
    u8* code = nullptr; u8* p = nullptr; u8* first = nullptr; const u8* leave = nullptr;
    using Enter = u32 (VUJIT_ABI *)(Core*, const u8*);
    Enter enter = nullptr;
    std::vector<std::unique_ptr<VjProgram>> programs;
    VjProgram* cur = nullptr;
    std::array<VjProgram*, 8> recent{};
    std::unordered_multimap<u64, VjProgram*> by_hash;
    std::vector<VjExit*> exit_ids;
    u64 compiled = 0;

    VuJit() {
        if (!has_sse41()) return;
#ifdef _WIN32
        code = (u8*)VirtualAlloc(nullptr, VJ_CODE, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
#else
        void* m = mmap(nullptr, VJ_CODE, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        code = m == MAP_FAILED ? nullptr : (u8*)m;
#endif
        p = code;
    }
    ~VuJit() {
        if (!code) return;
#ifdef _WIN32
        VirtualFree(code, 0, MEM_RELEASE);
#else
        munmap(code, VJ_CODE);
#endif
    }
    VuJit(const VuJit&) = delete;
    static bool has_sse41() {
#ifdef _MSC_VER
        int r[4]; __cpuid(r, 1); return (r[2] >> 19) & 1;
#else
        return __builtin_cpu_supports("sse4.1");
#endif
    }

    // ---- helpers called from the generated code ----
    static void VUJIT_ABI h_upper(Core* c, const VuPair* d, u32 slot) {
        Q res{}; u32 wreg = 0, wdest = 0;
        c->fh = c->ft_ = 0;
        c->upper(*d, (u32)(d->raw >> 32), res, wreg, wdest);
        c->jf.up = res;
        if (c->ft_) c->jf.slot[slot] = c->fq[0].mac;
        c->fh = c->ft_ = 0;
    }
    static void VUJIT_ABI h_lower(Core* c, u32 l, u32 uw) {
        s64 target = -1;
        c->uw = (int)uw; c->lower(l, 0, target); c->uw = 0;
    }
    static void VUJIT_ABI h_send(Core* c) { c->send(c->jf.due); }

    // ---- encoder ----
    // Fixed registers: rbx = VuRegs, r12 = VU1 data memory, r13 = Core, r14 = VJ_CONST
    enum { RAX, RCX, RDX, RBX, RSP, RBP, RSI, RDI, R8, R9, R10, R11, R12, R13, R14, R15 };
    struct M { int base; s32 disp; int index; M(int b, s32 d, int i = -1) : base(b), disp(d), index(i) {} };
    void b(std::initializer_list<int> l) { for (int x : l) *p++ = (u8)x; }
    void d32(u32 v) { std::memcpy(p, &v, 4); p += 4; }
    void d64(u64 v) { std::memcpy(p, &v, 8); p += 8; }
    void rex(bool w, int reg, int index, int base) {
        const int x = 0x40 | (w ? 8 : 0) | ((reg >> 3) << 2) | ((index >> 3) << 1) | (base >> 3);
        if (x != 0x40) b({x});
    }
    // [prefix] [rex] opcode modrm(reg, memory)
    void op(int pre, std::initializer_list<int> opc, int reg, M m, bool w = false) {
        if (pre) b({pre});
        rex(w, reg, m.index < 0 ? 0 : m.index, m.base);
        b(opc);
        if (m.index >= 0 || (m.base & 7) == 4) b({0x84 | (reg & 7) << 3, ((m.index < 0 ? 4 : m.index & 7) << 3) | (m.base & 7)});
        else b({0x80 | (reg & 7) << 3 | (m.base & 7)});
        d32((u32)m.disp);
    }
    // [prefix] [rex] opcode modrm(reg, register)
    void rr(int pre, std::initializer_list<int> opc, int reg, int rm, bool w = false) {
        if (pre) b({pre});
        rex(w, reg, 0, rm);
        b(opc);
        b({0xC0 | (reg & 7) << 3 | (rm & 7)});
    }
    u8* jcc(int cc) { b({0x0F, 0x80 | cc}); d32(0); return p - 4; }
    u8* jmp() { b({0xE9}); d32(0); return p - 4; }
    static void link(u8* at, const u8* to) { const s32 rel = (s32)(to - (at + 4)); std::memcpy(at, &rel, 4); }
    void call(const void* fn) { b({0x48, 0xB8}); d64((u64)fn); b({0xFF, 0xD0}); }
    void arg_core() {
#ifdef VUJIT_WIN64
        rr(0, {0x89}, R13, RCX, true);
#else
        rr(0, {0x89}, R13, RDI, true);
#endif
    }
    void arg2(u64 v) {
#ifdef VUJIT_WIN64
        b({0x48, 0xBA}); d64(v);
#else
        b({0x48, 0xBE}); d64(v);
#endif
    }
    void arg3(u32 v) {
#ifdef VUJIT_WIN64
        b({0x41, 0xB8}); d32(v);
#else
        b({0xBA}); d32(v);
#endif
    }
    static M K(int i) { return M(R14, i * 16); }
    // SSE
    void movu_load(int x, M m) { op(0xF3, {0x0F, 0x6F}, x, m); }
    void movu_store(M m, int x) { op(0xF3, {0x0F, 0x7F}, x, m); }
    void mova(int d, int s) { rr(0x66, {0x0F, 0x6F}, d, s); }
    void sse(int opc, int d, int s) { rr(0x66, {0x0F, opc}, d, s); }            // pand, pxor, por ... (66 0F xx)
    void ssem(int opc, int d, M m) { op(0x66, {0x0F, opc}, d, m); }
    void ps(int opc, int d, int s) { rr(0, {0x0F, opc}, d, s); }                // addps ... (0F xx)
    void psm(int opc, int d, M m) { op(0, {0x0F, opc}, d, m); }
    void cmpps(int d, int s, int pred) { ps(0xC2, d, s); b({pred}); }
    void cmppsm(int d, M m, int pred) { psm(0xC2, d, m); b({pred}); }
    void pshufd(int d, int s, int imm) { rr(0x66, {0x0F, 0x70}, d, s); b({imm}); }
    void blendps(int d, int s, int imm) { rr(0x66, {0x0F, 0x3A, 0x0C}, d, s); b({imm}); }
    void movmskps(int r, int x) { rr(0, {0x0F, 0x50}, r, x); }
    // GPR
    void load32(int r, M m) { op(0, {0x8B}, r, m); }
    void store32(M m, int r) { op(0, {0x89}, r, m); }
    void store16(M m, int r) { op(0x66, {0x89}, r, m); }
    void movzx16(int r, M m) { op(0, {0x0F, 0xB7}, r, m); }
    void movsx16(int r, M m) { op(0, {0x0F, 0xBF}, r, m); }
    void imm_store(M m, u32 v) { op(0, {0xC7}, 0, m); d32(v); }
    void alu_imm(int ext, int r, u32 v) { rr(0, {0x81}, ext, r); d32(v); }     // 0 add 1 or 4 and 5 sub 7 cmp
    void shift(int ext, int r, int n) { rr(0, {0xC1}, ext, r); b({n}); }       // 4 shl 5 shr

    void stubs() {
        enter = (Enter)p;
        b({0x53, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xEC, 32});   // push rbx r12-r15
#ifdef VUJIT_WIN64
        b({0x49, 0x89, 0xCD, 0x48, 0x89, 0xD0});              // mov r13,rcx; mov rax,rdx
#else
        b({0x49, 0x89, 0xFD, 0x48, 0x89, 0xF0});              // mov r13,rdi; mov rax,rsi
#endif
        cur_core_loads();
        b({0xFF, 0xE0});                                      // jmp rax
        leave = p;
        b({0x48, 0x83, 0xC4, 32, 0x41, 0x5F, 0x41, 0x5E, 0x41, 0x5D, 0x41, 0x5C, 0x5B, 0xC3});
        first = p;
    }
    Core* core = nullptr;                                     // only used to compute field offsets
    s32 C(const void* field) const { return (s32)((const u8*)field - (const u8*)core); }
    s32 G(const void* field) const { return (s32)((const u8*)field - (const u8*)core->g.vf); }
    M CM(const void* field) const { return M(R13, C(field)); }
    M GM(const void* field) const { return M(RBX, G(field)); }
    M VF(u32 r) const { return GM(&core->g.vf[r]); }
    M VI(u32 r) const { return GM(&core->g.vi[r & 15]); }
    void cur_core_loads() {
        op(0, {0x8B}, RBX, CM(&core->jf.regs), true);
        op(0, {0x8B}, R12, CM(&core->data), true);
        b({0x49, 0xBE}); d64((u64)VJ_CONST);                  // mov r14, imm64
    }

    void flush() { programs.clear(); by_hash.clear(); recent.fill(nullptr); cur = nullptr; exit_ids.clear(); p = first; }

    // Picks the blocks belonging to what is in micro memory now, and returns whether flags must be produced.
    // Games go back and forth between a few microprograms: those used last are compared first (as microVU's
    // quick list does); only something else is hashed.
    bool select(const u8* micro, bool hack, bool written) {
        if (cur && !written && cur->hack == hack) return cur->flags;
        auto same = [&](const VjProgram* pr) { return pr->hack == hack && !std::memcmp(pr->image.data(), micro, 0x4000); };
        if (cur && same(cur)) return cur->flags;
        for (size_t i = 1; i < recent.size(); i++)
            if (recent[i] && same(recent[i])) { use(recent[i], i); return cur->flags; }
        u64 h[4] = {1, 2, 3, 4};                                  // four independent streams
        for (int i = 0; i < 0x4000; i += 32)
            for (int k = 0; k < 4; k++) { u64 w; std::memcpy(&w, micro + i + k * 8, 8); h[k] = (h[k] ^ w) * 1099511628211ull; }
        const u64 hash = h[0] ^ (h[1] >> 17 | h[1] << 47) ^ (h[2] >> 31 | h[2] << 33) ^ (h[3] >> 47 | h[3] << 17);
        auto range = by_hash.equal_range(hash);
        for (auto it = range.first; it != range.second; ++it)
            if (same(it->second)) { use(it->second, recent.size() - 1); return cur->flags; }
        if (programs.size() >= VJ_MAX_PROGRAMS) flush();
        programs.push_back(std::make_unique<VjProgram>());
        VjProgram* pr = programs.back().get();
        pr->hack = hack; pr->flags = !hack || Core::reads_flag_registers(micro); pr->image.assign(micro, micro + 0x4000);
        by_hash.emplace(hash, pr);
        use(pr, recent.size() - 1);
        return pr->flags;
    }
    void use(VjProgram* pr, size_t from) {                        // to the front of the recent list
        for (size_t i = from; i > 0; i--) recent[i] = recent[i - 1];
        recent[0] = cur = pr;
    }

    // ---- compiler ----
    struct Slow { u8* from; const u8* back; const VuPair* d; u32 slot; };
    struct Sim {
        u64 cyc = 16; u64 vfr[32][4]{}, vir[16]{};
        struct F { u64 at; bool clip; u32 slot; } f[8]{}; u32 fh = 0, ft = 0;
        bool qpend = false, ppend = false; u64 qat = 0, pat = 0;
        u32 old_reg = 0; bool kick = false;
    };
    u8 clean[33]{};                        // lanes (x = 8) of VF / ACC known to hold ordinary VU numbers
    std::vector<Slow> slow;

    static Sim unpack_state(const VjState& s) {
        Sim m;
        for (int r = 0; r < 32; r++) for (int c = 0; c < 4; c++) m.vfr[r][c] = m.cyc + s.vf[r][c];
        for (int r = 0; r < 16; r++) m.vir[r] = m.cyc + s.vi[r];
        for (int i = 0; i < s.nf; i++) m.f[i] = {m.cyc + s.f[i].rel, s.f[i].clip != 0, (u32)i};
        m.ft = s.nf;
        m.qpend = s.q != 0; m.qat = m.cyc + (s.q ? s.q - 1 : 0);
        m.ppend = s.p != 0; m.pat = m.cyc + (s.p ? s.p - 1 : 0);
        m.old_reg = s.old_reg; m.kick = s.kick != 0;
        return m;
    }
    static VjState pack_state(const Sim& m) {
        VjState s; std::memset(&s, 0, sizeof s);
        auto rel = [&](u64 at) { return (u8)(at > m.cyc ? at - m.cyc : 0); };
        for (int r = 0; r < 32; r++) for (int c = 0; c < 4; c++) s.vf[r][c] = rel(m.vfr[r][c]);
        for (int r = 0; r < 16; r++) s.vi[r] = rel(m.vir[r]);
        for (u32 i = m.fh; i != m.ft; i++) s.f[s.nf++] = {rel(m.f[i & 7].at), (u8)m.f[i & 7].clip};
        s.q = m.qpend ? (u8)(rel(m.qat) + 1) : 0;
        s.p = m.ppend ? (u8)(rel(m.pat) + 1) : 0;
        s.old_reg = (u8)m.old_reg; s.kick = m.kick;
        return s;
    }

    // ---- committing delayed results ----
    void commit_flag(const Sim::F& f) {
        Core& c = *core;
        load32(RAX, CM(&c.jf.slot[f.slot]));
        if (f.clip) { store32(GM(c.g.clip), RAX); return; }
        store32(GM(c.g.mac), RAX);
        // ecx = one status bit per non-zero nibble of the MAC flags
        static const int test[4][2] = {{0xA8, 0x0F}, {0xA8, 0xF0}, {0xF6, 0x0F}, {0xF6, 0xF0}};
        rr(0, {0x31}, RCX, RCX);
        for (int k = 0; k < 4; k++) {
            if (k < 2) b({test[k][0], test[k][1]}); else b({0xF6, 0xC4, test[k][1]});   // test al / ah, imm
            b({0x0F, 0x95, 0xC2, 0x0F, 0xB6, 0xD2});                                    // setnz dl; movzx edx,dl
            if (!k) rr(0, {0x89}, RDX, RCX);
            else b({0x8D, 0x0C, (k << 6) | 0x11});                                      // lea ecx,[rcx+rdx*2^k]
        }
        rr(0, {0x89}, RCX, RAX); shift(4, RAX, 6); rr(0, {0x09}, RAX, RCX);
        load32(RAX, GM(c.g.status)); alu_imm(4, RAX, 0xFF0); rr(0, {0x09}, RCX, RAX); store32(GM(c.g.status), RAX);
    }
    void commit_q() {
        Core& c = *core;
        load32(RAX, CM(&c.qval)); store32(GM(c.g.q), RAX);
        load32(RCX, CM(&c.qst)); rr(0, {0x89}, RCX, RAX); shift(4, RAX, 6); rr(0, {0x09}, RAX, RCX);
        load32(RAX, GM(c.g.status)); alu_imm(4, RAX, ~0x30u); rr(0, {0x09}, RCX, RAX); store32(GM(c.g.status), RAX);
    }
    void commit_p() { load32(RAX, CM(&core->pval)); store32(GM(core->g.p), RAX); }
    void retire(Sim& m, u64 now) {
        while (m.fh != m.ft && m.f[m.fh & 7].at <= now) commit_flag(m.f[m.fh++ & 7]);
        if (m.qpend && m.qat <= now) { commit_q(); m.qpend = false; }
        if (m.ppend && m.pat <= now) { commit_p(); m.ppend = false; }
    }
    // Flag instances still in flight move to slots 0..n-1, where the next block expects them
    void canonical_slots(const Sim& m) {
        const u32 n = m.ft - m.fh;
        bool same = true;
        for (u32 i = 0; i < n; i++) same &= m.f[(m.fh + i) & 7].slot == i;
        if (same) return;
        for (u32 i = 0; i < n; i++) { load32(RAX, CM(&core->jf.slot[m.f[(m.fh + i) & 7].slot])); store32(CM(&core->jf.tmp[i]), RAX); }
        for (u32 i = 0; i < n; i++) { load32(RAX, CM(&core->jf.tmp[i])); store32(CM(&core->jf.slot[i]), RAX); }
    }

    // ---- upper ----
    // in() on four lanes of xmm x (uses xmm s)
    void clamp(int x, int s) {
        op(0x66, {0x0F, 0x38, 0x39}, x, K(K_MAXPOS));              // pminsd
        op(0x66, {0x0F, 0x38, 0x3B}, x, K(K_MAXNEG));              // pminud
        mova(s, x); ssem(0xDB, s, K(K_EXP)); ssem(0x76, s, K(K_ZERO)); ssem(0xDB, s, K(K_ABS)); sse(0xDF, s, x); mova(x, s);
    }
    void write_vec(M to, int x, u32 dest) {   // x (clobbers xmm5) -> memory, only the lanes in dest
        if (dest == 15) { movu_store(to, x); return; }
        movu_load(5, to); blendps(5, x, REV4[dest]); movu_store(to, 5);
    }
    void operand(int x, u32 reg, bool is_clean, int broadcast = -1) {
        movu_load(x, VF(reg));
        if (broadcast >= 0) pshufd(x, x, broadcast * 0x55);
        if (!is_clean) clamp(x, 4);
    }
    void arithmetic(const VuPair& d, bool flags, u32 slot) {
        Core& c = *core;
        const u32 dest = d.dest;
        const bool mac = d.k == MADD || d.k == MSUB;
        const u8 need = (u8)dest;
        operand(0, d.fs, (clean[d.fs] & need) == need);
        if (d.src == BC) operand(1, d.ft, (clean[d.ft] & (8 >> d.sel)) != 0, d.sel);
        else if (d.src == VEC) operand(1, d.ft, (clean[d.ft] & need) == need);
        else {
            op(0x66, {0x0F, 0x6E}, 1, GM(d.src == QREG ? c.g.q : c.g.i)); pshufd(1, 1, 0); clamp(1, 4);
        }
        // risk (xmm4): lanes whose result might overflow or underflow take the exact path in the interpreter
        auto near_limits = [&](int v, bool product) {   // -> xmm4, uses xmm5
            mova(4, v); ssem(0xDB, 4, K(K_ABS));                     // xmm4 = |v|
            mova(5, 4); cmppsm(5, K(K_MINN), 2);                     // xmm5 = |v| <= min normal
            cmppsm(4, K(K_MAXPOS), 5);                               // xmm4 = |v| >= max  (not less than)
            if (product) {                                           // tiny from non-zero operands
                mova(3, 0); cmppsm(3, K(K_ZERO), 4); ps(0x54, 5, 3);
                mova(3, 1); cmppsm(3, K(K_ZERO), 4); ps(0x54, 5, 3);
            } else { mova(3, v); cmppsm(3, K(K_ZERO), 4); ps(0x54, 5, 3); }
            ps(0x56, 4, 5);
        };
        if (!mac) {
            // near_limits needs xmm3 as scratch, so the result lives in xmm2
            mova(2, 0); ps(d.k == ADD ? 0x58 : d.k == SUB ? 0x5C : 0x59, 2, 1);
            near_limits(2, d.k == MUL);
            movmskps(RAX, 4);
        } else {
            mova(2, 0); ps(0x59, 2, 1);                              // p = x * y
            near_limits(2, true); movmskps(RCX, 4);
            movu_load(3, GM(c.g.acc)); if ((clean[32] & need) != need) clamp(3, 4);
            ps(d.k == MADD ? 0x58 : 0x5C, 3, 2); mova(2, 3);         // r = z +- p
            near_limits(2, false); movmskps(RAX, 4); rr(0, {0x09}, RCX, RAX);
        }
        rr(0, {0xF7}, 0, RAX); d32(REV4[dest]);                      // test eax, lanes
        u8* to_slow = jcc(0x5);
        if (flags) {
            pshufd(4, 2, 0x1B); movmskps(RAX, 4);                    // sign, x in bit 3
            sse(0xEF, 5, 5); cmpps(5, 4, 0); movmskps(RCX, 5);       // zero
            alu_imm(4, RAX, dest); shift(4, RAX, 4); alu_imm(4, RCX, dest); rr(0, {0x09}, RCX, RAX);
            store32(CM(&c.jf.slot[slot]), RAX);
        }
        if (d.to_acc) write_vec(GM(c.g.acc), 2, dest);
        slow.push_back({to_slow, p, &d, slot});
    }
    // Emits the upper instruction. Returns the VF register it writes (0: none); its value is then in xmm2.
    u32 upper(const VuPair& d, bool flags, u32 slot, u32& wdest) {
        Core& c = *core;
        const u32 dest = d.dest;
        wdest = dest;
        switch (d.kind) {
        case U_ARITH:
            arithmetic(d, flags, slot);
            return d.to_acc ? 0 : d.fd;
        case U_MINMAX: {
            movu_load(0, VF(d.fs));
            if (d.src == BC) { movu_load(1, VF(d.ft)); pshufd(1, 1, d.sel * 0x55); }
            else if (d.src == VEC) movu_load(1, VF(d.ft));
            else { op(0x66, {0x0F, 0x6E}, 1, GM(d.src == QREG ? c.g.q : c.g.i)); pshufd(1, 1, 0); }
            auto order = [&](int to, int from) { mova(to, from); rr(0x66, {0x0F, 0x72}, 4, to); b({31}); rr(0x66, {0x0F, 0x72}, 2, to); b({1}); sse(0xEF, to, from); };
            order(2, 0); order(3, 1); sse(0x66, 2, 3);               // xmm2 = a > b
            // MAX: gt ? a : b    MINI: gt ? b : a
            const int yes = d.k == MINI ? 1 : 0, no = d.k == MINI ? 0 : 1;
            mova(3, yes); sse(0xDB, 3, 2); sse(0xDF, 2, no); sse(0xEB, 2, 3);
            if (d.to_acc) write_vec(GM(c.g.acc), 2, dest);
            return d.to_acc ? 0 : d.fd;
        }
        case U_ITOF:
            movu_load(0, VF(d.fs)); ps(0x5B, 0, 0); psm(0x59, 0, K(K_ITOF + d.sel));
            mova(2, 0);
            return d.ft;
        case U_FTOI:
            operand(0, d.fs, (clean[d.fs] & dest) == dest);
            psm(0x59, 0, K(K_FTOI + d.sel));
            movu_load(1, K(K_2P31)); cmpps(1, 0, 2);                 // 2^31 <= f
            rr(0xF3, {0x0F, 0x5B}, 0, 0); sse(0xEF, 0, 1);           // cvttps2dq, flip on positive overflow
            mova(2, 0);
            return d.ft;
        case U_ABS:
            movu_load(0, VF(d.fs)); ssem(0xDB, 0, K(K_ABS)); mova(2, 0);
            return d.ft;
        case U_CLIP: {
            load32(RAX, GM(&c.g.vf[d.ft].w[3]));
            rr(0, {0x89}, RAX, RCX); alu_imm(4, RCX, 0x7FFFFFFF);
            b({0xA9}); d32(0x7F800000);                              // test eax, exponent
            b({0xBA}); d32(0x007FFFFF);                              // mov edx
            rr(0, {0x0F, 0x44}, RCX, RDX);                           // cmovz ecx, edx
            rr(0x66, {0x0F, 0x6E}, 1, RCX); pshufd(1, 1, 0);
            movu_load(0, VF(d.fs)); mova(2, 0); ssem(0xEF, 2, K(K_SIGN));
            sse(0x66, 0, 1); sse(0x66, 2, 1);                        // a > w, -a > w
            mova(3, 0); sse(0x62, 3, 2); sse(0x6A, 0, 2);            // interleave: x+ x- y+ y- / z+ z-
            movmskps(RAX, 3); movmskps(RCX, 0); alu_imm(4, RCX, 3); shift(4, RCX, 4); rr(0, {0x09}, RCX, RAX);
            load32(RCX, CM(&c.clip_now)); shift(4, RCX, 6); rr(0, {0x09}, RCX, RAX); alu_imm(4, RAX, 0xFFFFFF);
            store32(CM(&c.clip_now), RAX); store32(CM(&c.jf.slot[slot]), RAX);
            return 0;
        }
        case U_OPM:
            pointer_call(d, slot);
            movu_load(2, CM(&c.jf.up));
            return d.to_acc ? 0 : (wdest = 14, d.fd);
        default: return 0;
        }
    }
    void pointer_call(const VuPair& d, u32 slot) {
        arg_core(); arg2((u64)&d); arg3(slot); call((const void*)&h_upper);
    }

    // ---- lower ----
    static bool is_branch(u32 l) {
        const u32 top = l >> 25;
        return top == 0x20 || top == 0x21 || top == 0x24 || top == 0x25 || top == 0x28 || top == 0x29 || (top >= 0x2C && top <= 0x2F);
    }
    static bool known_lower(u32 l) {
        const u32 top = l >> 25;
        if (top == 0x40) {
            const u32 f = l & 63;
            if (f < 0x3C) return f == 0x30 || f == 0x31 || f == 0x32 || f == 0x34 || f == 0x35;
            const u32 o = (f & 3) | (((l >> 6) & 31) << 2);
            return o == 0x30 || o == 0x31 || (o >= 0x34 && o <= 0x43) || o == 0x64 || o == 0x68 || o == 0x69 || o == 0x6C ||
                   (o >= 0x70 && o <= 0x76) || (o >= 0x78 && o <= 0x7E);
        }
        if (is_branch(l)) return true;
        return top == 0x00 || top == 0x01 || top == 0x04 || top == 0x05 || top == 0x08 || top == 0x09 ||
               (top >= 0x10 && top <= 0x18) || top == 0x1A || top == 0x1B || top == 0x1C;
    }
    static bool pair_ok(u64 raw) {
        VuPair d; Core::decode(d, raw);
        return d.kind != U_UNKNOWN && ((u32)(raw >> 63) || known_lower((u32)raw));
    }
    // eax = byte offset in data memory of quadword vi[r] + add
    void address(u32 r, s32 add) {
        movzx16(RAX, VI(r));
        if (add) alu_imm(0, RAX, (u32)add);
        alu_imm(4, RAX, 0x3FF); shift(4, RAX, 4);
    }
    M dmem(s32 off = 0) { return M(R12, off, RAX); }
    void lq(u32 reg, u32 dest, u32 uw) {   // eax = address
        if (!reg || reg == uw || !dest) return;
        movu_load(0, dmem()); write_vec(VF(reg), 0, dest); clean[reg] &= (u8)~dest;
    }
    void sq(u32 reg, u32 dest) {
        if (!dest) return;
        movu_load(0, VF(reg)); write_vec(dmem(), 0, dest);
    }
    void set_vi(u32 r, int from) { if (r & 15) store16(VI(r), from); }
    // integer ALU result in ecx; a branch in the next pair still sees the old value
    void alu_result(u32 r, u32& new_old) {
        if (!(r & 15)) return;
        movzx16(RDX, VI(r)); store32(CM(&core->jf.old_val), RDX);
        store16(VI(r), RCX); new_old = r & 15;
    }
    void ilw(u32 t, u32 dest, Sim& m) {    // eax = address
        if (!t) return;
        for (int c = 3; c >= 0; c--) if (dest & (8 >> c)) { movzx16(RCX, dmem(c * 4)); set_vi(t, RCX); break; }
        m.vir[t] = m.cyc + 4;
    }
    void isw(u32 t, u32 dest) {
        movzx16(RCX, VI(t));
        for (int c = 0; c < 4; c++) if (dest & (8 >> c)) store32(dmem(c * 4), RCX);
    }
    void helper_lower(u32 l, u32 uw) { arg_core(); arg2(l); arg3(uw); call((const void*)&h_lower); }
    void set_flag_vi(u32 r, int cc) {      // vi[r] = condition ? 1 : 0, flags already set
        b({0x0F, 0x90 | cc, 0xC0, 0x0F, 0xB6, 0xC0}); set_vi(r, RAX);
    }

    struct Branch { bool active = false, conditional = false, indirect = false; u32 target = 0; };

    void lower(u32 l, u32 pc_next, u32 uw, Sim& m, u32& new_old, u32 slot, Branch& br) {
        Core& c = *core;
        const u32 top = l >> 25, dest = (l >> 21) & 15, it = (l >> 16) & 31, is = (l >> 11) & 31, id = (l >> 6) & 31;
        const u32 t = it & 15;
        const s32 imm11 = sext(l & 0x7FF, 11);
        const u32 imm12 = (((l >> 21) & 1) << 11) | (l & 0x7FF), imm24 = l & 0xFFFFFF;
        const u32 imm15 = ((l >> 10) & 0x7800) | (l & 0x7FF);
        const u32 rel = (pc_next + imm11 * 8) & c.cmask;
        auto bv = [&](int r, u32 reg) {    // branch operand, old value if the pair before just changed it
            reg &= 15;
            if (reg && reg == m.old_reg) movsx16(r, CM(&c.jf.old_val)); else movsx16(r, VI(reg));
        };
        auto conditional = [&](int cc) {
            b({0x0F, 0x90 | cc, 0xC0, 0x0F, 0xB6, 0xC0}); store32(CM(&c.jf.taken), RAX);
            br = {true, true, false, rel};
        };
        auto link_reg = [&] { if (t) { b({0xB9}); d32((pc_next + 8) / 8); set_vi(t, RCX); } };
        auto jump_reg = [&] { movzx16(RAX, VI(is)); shift(4, RAX, 3); alu_imm(4, RAX, c.cmask); store32(CM(&c.jf.target), RAX); br = {true, false, true, 0}; };
        auto clip_and = [&] { load32(RAX, GM(c.g.clip)); };
        switch (top) {
        case 0x00: address(is, imm11); lq(it, dest, uw); return;
        case 0x01: address(it, imm11); sq(is, dest); return;
        case 0x04: address(is, imm11); ilw(t, dest, m); return;
        case 0x05: address(is, imm11); isw(t, dest); return;
        case 0x08: movzx16(RCX, VI(is)); alu_imm(0, RCX, imm15); alu_result(t, new_old); return;
        case 0x09: movzx16(RCX, VI(is)); alu_imm(5, RCX, imm15); alu_result(t, new_old); return;
        case 0x10: clip_and(); alu_imm(7, RAX, imm24); set_flag_vi(1, 0x4); return;
        case 0x11:
            imm_store(CM(&c.clip_now), imm24); imm_store(CM(&c.jf.slot[slot]), imm24);
            m.f[m.ft++ & 7] = {m.cyc + 4, true, slot};
            return;
        case 0x12: clip_and(); b({0xA9}); d32(imm24); set_flag_vi(1, 0x5); return;
        case 0x13: clip_and(); alu_imm(1, RAX, imm24); alu_imm(7, RAX, 0xFFFFFF); set_flag_vi(1, 0x4); return;
        case 0x14: load32(RAX, GM(c.g.status)); alu_imm(4, RAX, 0xFFF); alu_imm(7, RAX, imm12); set_flag_vi(t, 0x4); return;
        case 0x15: load32(RAX, GM(c.g.status)); alu_imm(4, RAX, 0x3F); alu_imm(1, RAX, imm12 & 0xFC0); store32(GM(c.g.status), RAX); return;
        case 0x16: load32(RAX, GM(c.g.status)); alu_imm(4, RAX, imm12); set_vi(t, RAX); return;
        case 0x17: load32(RAX, GM(c.g.status)); alu_imm(4, RAX, 0xFFF); alu_imm(1, RAX, imm12); set_vi(t, RAX); return;
        case 0x18: movzx16(RAX, GM(c.g.mac)); movzx16(RCX, VI(is)); rr(0, {0x39}, RCX, RAX); set_flag_vi(t, 0x4); return;
        case 0x1A: load32(RAX, GM(c.g.mac)); movzx16(RCX, VI(is)); rr(0, {0x21}, RCX, RAX); set_vi(t, RAX); return;
        case 0x1B: movzx16(RAX, GM(c.g.mac)); movzx16(RCX, VI(is)); rr(0, {0x09}, RCX, RAX); set_vi(t, RAX); return;
        case 0x1C: clip_and(); alu_imm(4, RAX, 0xFFF); set_vi(t, RAX); return;
        case 0x20: br = {true, false, false, rel}; return;
        case 0x21: br = {true, false, false, rel}; link_reg(); return;
        case 0x24: jump_reg(); return;
        case 0x25: jump_reg(); link_reg(); return;
        case 0x28: bv(RAX, it); bv(RCX, is); rr(0, {0x39}, RCX, RAX); conditional(0x4); return;
        case 0x29: bv(RAX, it); bv(RCX, is); rr(0, {0x39}, RCX, RAX); conditional(0x5); return;
        case 0x2C: bv(RAX, is); alu_imm(7, RAX, 0); conditional(0xC); return;
        case 0x2D: bv(RAX, is); alu_imm(7, RAX, 0); conditional(0xF); return;
        case 0x2E: bv(RAX, is); alu_imm(7, RAX, 0); conditional(0xE); return;
        case 0x2F: bv(RAX, is); alu_imm(7, RAX, 0); conditional(0xD); return;
        case 0x40: break;
        default: return;
        }
        const u32 f = l & 63, fsf = (l >> 21) & 3;
        if (f < 0x3C) {
            movzx16(RCX, VI(is));
            if (f == 0x32) { alu_imm(0, RCX, (u32)sext(id, 5)); alu_result(t, new_old); return; }
            movzx16(RAX, VI(it));
            rr(0, {f == 0x30 ? 0x01 : f == 0x31 ? 0x29 : f == 0x34 ? 0x21 : 0x09}, RAX, RCX);
            alu_result(id, new_old);
            return;
        }
        const u32 o = (f & 3) | (((l >> 6) & 31) << 2);
        const bool write = it && it != uw && dest;
        auto fdiv = [&](int lat) { helper_lower(l, uw); m.qat = m.cyc + lat; m.qpend = true; };
        auto efu = [&](int lat) { helper_lower(l, uw); m.pat = m.cyc + lat; m.ppend = true; };
        switch (o) {
        case 0x30: case 0x31:
            if (!write) return;
            movu_load(0, VF(is)); if (o == 0x31) pshufd(0, 0, 0x39);
            write_vec(VF(it), 0, dest); clean[it] &= (u8)~dest; return;
        case 0x34: address(is, 0); lq(it, dest, uw); movzx16(RCX, VI(is)); alu_imm(0, RCX, 1); alu_result(is, new_old); return;
        case 0x35: address(it, 0); sq(is, dest); movzx16(RCX, VI(it)); alu_imm(0, RCX, 1); alu_result(t, new_old); return;
        case 0x36: movzx16(RCX, VI(is)); alu_imm(5, RCX, 1); alu_result(is, new_old); address(is, 0); lq(it, dest, uw); return;
        case 0x37: movzx16(RCX, VI(it)); alu_imm(5, RCX, 1); alu_result(t, new_old); address(it, 0); sq(is, dest); return;
        case 0x38: case 0x39: fdiv(7); return;
        case 0x3A: fdiv(13); return;
        case 0x3B: case 0x7B: return;
        case 0x3C: load32(RCX, GM(&c.g.vf[is].w[fsf])); alu_result(t, new_old); return;
        case 0x3D:
            if (!write) return;
            movsx16(RAX, VI(is)); rr(0x66, {0x0F, 0x6E}, 0, RAX); pshufd(0, 0, 0);
            write_vec(VF(it), 0, dest); clean[it] &= (u8)~dest; return;
        case 0x3E: address(is, 0); ilw(t, dest, m); return;
        case 0x3F: address(is, 0); isw(t, dest); return;
        case 0x40: case 0x41: case 0x64: helper_lower(l, uw); if (write) clean[it] &= (u8)~dest; return;
        case 0x6C: movzx16(RAX, VI(is)); store32(CM(&c.kick), RAX); m.kick = true; return;
        case 0x70: efu(11); return;
        case 0x71: case 0x72: efu(18); return;
        case 0x73: efu(24); return;
        case 0x74: case 0x75: efu(54); return;
        case 0x76: case 0x78: case 0x7A: efu(12); return;
        case 0x79: efu(18); return;
        case 0x7C: efu(29); return;
        case 0x7D: efu(54); return;
        case 0x7E: efu(44); return;
        default: helper_lower(l, uw); return;   // RINIT, RXOR, XTOP, XITOP
        }
    }

    void exit_block(const Sim& m, u32 pc, bool end, bool indirect) {
        cur->exits.push_back({pc, end, indirect, false, pack_state(m), nullptr, nullptr});
        VjExit& x = cur->exits.back();
        const u32 id = (u32)exit_ids.size();
        exit_ids.push_back(&x);
        u8* at = jmp();                    // later patched to go straight to the next block
        link(at, p);
        x.patch = at;
        b({0xB8}); d32(id);                // mov eax, id
        link(jmp(), leave);
    }

    VjBlock* find(u32 pc, const VjState& s) {
        for (VjBlock* k : cur->at[pc >> 3]) if (!std::memcmp(&k->state, &s, sizeof s)) return k;
        return nullptr;
    }

    // nullptr: no room left in the code buffer
    VjBlock* compile(u32 start, const VjState& entry) {
        if (p + VJ_ROOM > code + VJ_CODE) return nullptr;
        cur->blocks.push_back({start, entry, p, false});
        VjBlock* blk = &cur->blocks.back();
        cur->at[start >> 3].push_back(blk);
        compiled++;

        Core& c = *core;
        const u8* micro = cur->image.data();
        const u32 cmask = c.cmask;
        auto fetch = [&](u32 pc) { u64 raw; std::memcpy(&raw, micro + pc, 8); return raw; };
        // How many pairs this block covers. A branch or an E bit takes its delay slot with it.
        u32 count = 0; bool ends = false;
        for (u32 pc = start; count < VJ_MAX_PAIRS && !ends; pc = (pc + 8) & cmask) {
            const u64 raw = fetch(pc), next = fetch((pc + 8) & cmask);
            if (!pair_ok(raw)) break;
            const bool br = !(raw >> 63) && is_branch((u32)raw), e = (raw >> 62) & 1;
            if (br || e) {
                const bool next_br = !(next >> 63) && is_branch((u32)next);
                if (!pair_ok(next) || next_br || (br && !e && ((next >> 62) & 1))) break;
                count += 2; ends = true;
            } else count++;
        }
        if (!count) { blk->interpret = true; return blk; }

        std::memset(clean, 0, sizeof clean); clean[0] = 15;
        slow.clear();
        // runaway guard
        op(0, {0x81}, 5, CM(&c.jf.budget)); d32(count);
        u8* out_of_budget = jcc(0x8);                                  // js

        Sim m = unpack_state(entry);
        Branch branch; bool end = false; u32 pc = start;
        for (u32 n = 0; n < count; n++) {
            const u64 raw = fetch(pc);
            cur->pairs.emplace_back();
            VuPair& d = cur->pairs.back();
            Core::decode(d, raw);
            const u32 l = (u32)raw, u = (u32)(raw >> 32);
            const bool ibit = u >> 31;
            const u32 lop = d.lop;

            const bool due = m.kick; m.kick = false;
            if (due) { load32(RAX, CM(&c.kick)); store32(CM(&c.jf.due), RAX); }

            u64 t = m.cyc;
            for (int i = 0; i < d.nvf; i++) for (int k = 0; k < 4; k++) if (d.vfmask[i] & (8 >> k)) t = std::max(t, m.vfr[d.vfreg[i]][k]);
            for (int i = 0; i < d.nvi; i++) t = std::max(t, m.vir[d.vireg[i]]);
            if (d.fdiv && m.qpend) t = std::max(t, m.qat);
            if (d.efu && m.ppend) t = std::max(t, lop == 0x7B ? m.pat - 1 : m.pat);
            if (t != m.cyc) m.old_reg = 0;
            m.cyc = t;
            retire(m, m.cyc);
            if (lop == 0x7B && m.ppend) { commit_p(); m.ppend = false; }

            const u32 cur_pc = pc;
            pc = (pc + 8) & cmask;

            // a free flag slot
            auto free_slot = [&] {
                for (u32 s = 0;; s++) {
                    bool used = false;
                    for (u32 i = m.fh; i != m.ft; i++) used |= m.f[i & 7].slot == s;
                    if (!used) return s;
                }
            };
            const bool pushes_mac = cur->flags && (d.kind == U_ARITH || d.kind == U_OPM);
            const bool pushes_clip = d.kind == U_CLIP;
            const u32 slot = (pushes_mac || pushes_clip) ? free_slot() : 7;
            u32 wdest = 0;
            const u32 wreg = upper(d, cur->flags, slot, wdest);
            if (pushes_mac) m.f[m.ft++ & 7] = {m.cyc + 4, false, slot};
            if (pushes_clip) m.f[m.ft++ & 7] = {m.cyc + 4, true, slot};

            const u32 it = (l >> 16) & 31, is = (l >> 11) & 31;
            const bool later = wreg && !ibit && (it == wreg || is == wreg);   // the lower one must read the old value
            auto commit_upper = [&] {
                write_vec(VF(wreg), 2, wdest);
                const bool stays_clean = d.kind == U_ARITH || d.kind == U_ITOF || d.kind == U_OPM;
                if (stays_clean) clean[wreg] |= (u8)wdest; else clean[wreg] &= (u8)~wdest;
            };
            if (wreg && !later) commit_upper();
            if (later) movu_store(CM(&c.jf.up), 2);     // the lower instruction may use every xmm register
            if (d.to_acc && d.kind == U_ARITH) clean[32] |= (u8)d.dest;
            else if (d.to_acc && (d.kind == U_MINMAX || d.kind == U_OPM)) clean[32] &= (u8)~(d.kind == U_OPM ? 14 : d.dest);

            u32 new_old = 0;
            if (ibit) imm_store(GM(c.g.i), l);
            else {
                const bool pushes = (l >> 25) == 0x11;
                lower(l, (cur_pc + 8) & cmask, wreg, m, new_old, pushes ? free_slot() : 0, branch);
            }
            if (later) { movu_load(2, CM(&c.jf.up)); commit_upper(); }
            m.old_reg = new_old;

            auto wrote = [&](u32 reg, u32 mask) { if (reg) for (int k = 0; k < 4; k++) if (mask & (8 >> k)) m.vfr[reg][k] = m.cyc + 4; };
            wrote(wreg, wdest);
            wrote(d.wr_reg, d.wr_mask);
            m.cyc++;
            if (due) { arg_core(); call((const void*)&h_send); }
            if (u & 0x40000000 && n + 1 < count) end = true;
        }

        // where to go next
        if (end) {
            if (m.kick) { load32(RAX, CM(&c.kick)); store32(CM(&c.jf.due), RAX); arg_core(); call((const void*)&h_send); m.kick = false; }
            retire(m, ~0ull);
        } else canonical_slots(m);
        // retire() above emptied the queues for an E bit; renumber what is left for the next block
        Sim out = m;
        u32 k = 0;
        for (u32 i = m.fh; i != m.ft; i++, k++) out.f[k] = {m.f[i & 7].at, m.f[i & 7].clip, k};
        out.fh = 0; out.ft = k;

        // E bit: the branch of the pair that carries it decides where MSCNT resumes. An E bit in the delay slot of a
        // branch never reaches here (the block stops before such a branch).
        if (branch.active && branch.indirect) exit_block(out, 0, end, true);
        else if (branch.active && branch.conditional) {
            op(0, {0x81}, 7, CM(&c.jf.taken)); d32(0);
            u8* taken = jcc(0x5);
            exit_block(out, pc, end, false);
            link(taken, p);
            exit_block(out, branch.target, end, false);
        } else exit_block(out, branch.active ? branch.target : pc, end, false);

        // out of budget: let the interpreter run the last pairs, from the start of this block
        link(out_of_budget, p);
        op(0, {0x81}, 0, CM(&c.jf.budget)); d32(count);
        cur->exits.push_back({start, false, false, true, entry, nullptr, nullptr});
        b({0xB8}); d32((u32)exit_ids.size()); exit_ids.push_back(&cur->exits.back());
        link(jmp(), leave);

        for (const Slow& s : slow) {
            link(s.from, p);
            pointer_call(*s.d, s.slot);
            // the helper has written ACC itself; a VF result is in jf.up, the fast path expects it in xmm2
            movu_load(2, CM(&core->jf.up));
            link(jmp(), s.back);
        }
        return blk;
    }

    // Puts the pipeline back into the interpreter's form and lets it finish the program
    u32 interpret(Core& c, u32 pc, const VjState& s, u32 done) {
        Sim m = unpack_state(s);
        c.cyc = m.cyc;
        for (int r = 0; r < 32; r++) {
            c.vfmax[r] = 0;
            for (int k = 0; k < 4; k++) { c.vfr[r][k] = m.vfr[r][k]; c.vfmax[r] = std::max(c.vfmax[r], m.vfr[r][k]); }
        }
        for (int r = 0; r < 16; r++) c.vir[r] = m.vir[r];
        c.fh = 0; c.ft_ = s.nf;
        for (u32 i = 0; i < s.nf; i++) {
            const u32 v = c.jf.slot[i];
            if (s.f[i].clip) c.fq[i] = {m.f[i].at, 0, 0, v, false, true};
            else {
                const u32 st = (v & 0x000F ? 1 : 0) | (v & 0x00F0 ? 2 : 0) | (v & 0x0F00 ? 4 : 0) | (v & 0xF000 ? 8 : 0);
                c.fq[i] = {m.f[i].at, v, st, 0, true, false};
            }
        }
        c.qpend = m.qpend; c.qat = m.qat; c.ppend = m.ppend; c.pat = m.pat;
        c.old_reg = (int)s.old_reg; c.old_val = (u16)c.jf.old_val;
        if (!s.kick) c.kick = -1;
        return c.run(pc, done);
    }

    u32 run(Core& c, u32 pc) {
        core = &c;
        if (!first) stubs();
        if (p + VJ_ROOM * 4 > code + VJ_CODE || exit_ids.size() > 200000) flush();
        c.flags = select(c.code, c.s.vu_flag_hack, c.s.vu_micro_written);
        c.s.vu_micro_written = false;
        c.jf.regs = c.g.vf;
        c.jf.budget = (s32)MAX_PAIRS;
        pc &= c.cmask;
        VjState state; std::memset(&state, 0, sizeof state);
        VjBlock* blk = find(pc, state);
        if (!blk) blk = compile(pc, state);
        for (;;) {
            if (!blk) return interpret(c, pc, state, MAX_PAIRS - (u32)c.jf.budget);
            if (blk->interpret) return interpret(c, blk->pc, blk->state, MAX_PAIRS - (u32)c.jf.budget);
            const u32 id = enter(&c, blk->code);
            VjExit& x = *exit_ids[id];
            if (x.bail) return interpret(c, x.pc, x.state, MAX_PAIRS - (u32)c.jf.budget);
            const u32 next = x.indirect ? c.jf.target : x.pc;
            if (x.end) { c.ran = MAX_PAIRS - (u32)c.jf.budget; return next; }
            pc = next; state = x.state;
            blk = x.to;
            if (!blk || x.indirect) {
                blk = find(pc, state);
                if (!blk) blk = compile(pc, state);
                if (blk && !x.indirect && !blk->interpret) { x.to = blk; link(x.patch, blk->code); }
            }
        }
    }
};
