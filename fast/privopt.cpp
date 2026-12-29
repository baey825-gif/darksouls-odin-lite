// SPDX-License-Identifier: GPL-3.0-only
// privopt: the original x86 code keeps every local variable and every temporary in its stack frame, and the recompiled C does the same in guest memory.
// Functions named P_* / PK_* start with a fake, constant stack pointer (VTOP). This tool finds every access to an address made from that constant, moves
// it to a private host object, and lets LLVM turn the object into registers. A function is only accepted if no such address can leave it.
#include "llvm/IR/Module.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/Operator.h"
#include "llvm/IR/Verifier.h"
#include "llvm/ADT/PostOrderIterator.h"
#include "llvm/IRReader/IRReader.h"
#include "llvm/Bitcode/BitcodeWriter.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Support/SourceMgr.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Analysis/ValueTracking.h"
#include "llvm/Analysis/ScalarEvolution.h"
#include "llvm/Analysis/ScalarEvolutionExpressions.h"
#include "llvm/Transforms/Utils/Local.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Support/TargetSelect.h"
#include "llvm/Target/TargetMachine.h"
#include <map>
#include <set>
#include <string>
using namespace llvm;
static const uint64_t VTOP = 0xE7F0000Cull, LO = VTOP - 0x20000, HI = VTOP + 0x100, ARGEND = VTOP + 240;
static bool inV(uint64_t v) { return v >= LO && v < HI; }
enum { NONE = 0, HEAP = 1, FRAME = 2, BACK = 4 }; // BACK = read back from the frame, from a place where a frame address was put
struct Job {
  Function& F; Value* M; const DataLayout& DL; Value* Fr = nullptr; std::map<Value*, unsigned> C; std::map<Value*, Value*> P; std::string why; int moved = 0;
  Job(Function& f) : F(f), M(f.getArg(1)), DL(f.getParent()->getDataLayout()) {}
  // What a value can be: HEAP = plain number or real guest address, FRAME = address in the private frame, BACK = maybe either, not known yet.
  // Two such classes for each value: the low 32 bits and the high 32 bits. Solved for the whole function at once, with the memory of the frame.
  static unsigned two(unsigned lo, unsigned hi = HEAP) { return lo | hi << 3; }
  static unsigned all(unsigned x) { return (x | x >> 3) & 7; }
  static unsigned blur(unsigned x) { x = all(x); return !x ? 0 : x & (FRAME | BACK) ? two(BACK, BACK) : two(HEAP, HEAP); }
  unsigned get2(Value* v) {
    if (auto* c = dyn_cast<Constant>(v)) {
      if (isa<UndefValue>(v)) return NONE; auto one = [](uint64_t x) { return inV(x & 0xffffffffu) ? (unsigned)FRAME : (unsigned)HEAP; };
      if (auto* n = dyn_cast<ConstantInt>(v)) { const unsigned w = n->getBitWidth(); if (w == 32) return two(one(n->getZExtValue())); if (w == 64) return two(one(n->getZExtValue()), one(n->getZExtValue() >> 32)); return hasV(c) ? two(BACK, BACK) : two(HEAP); }
      if (auto* f = dyn_cast<ConstantFP>(v)) { const uint64_t x = f->getValueAPF().bitcastToAPInt().getZExtValue(); return two(one(x), f->getType()->isDoubleTy() ? one(x >> 32) : HEAP); }
      return hasV(c) ? two(BACK, BACK) : two(HEAP); }
    if (!isa<Instruction>(v)) return two(HEAP); auto it = C.find(v); return it == C.end() ? NONE : it->second;
  }
  unsigned get(Value* v) { return get2(v) & 7; }
  unsigned cls(Value* v) { const unsigned r = get(v); return r ? r : HEAP; }
  unsigned anyc(Value* v) { return v->getType()->isPointerTy() || v->getType()->isVoidTy() ? (unsigned)HEAP : all(get2(v)); }
  // memory that belongs to this function: the frame and the local variables of the C code
  struct Place { const Value* obj = nullptr; int64_t off = 0; bool mine = false, known = false; }; std::map<Value*, Place> PL; std::map<std::pair<const Value*, int64_t>, unsigned> Mem; std::map<const Value*, unsigned> MemAll;
  bool owned(const Value* o) { return o == Fr || isa<AllocaInst>(o); }
  const Place& place(Value* p) { auto it = PL.find(p); if (it != PL.end()) return it->second; Place r; APInt o(64, 0); Value* b = p->stripAndAccumulateConstantOffsets(DL, o, true); if (owned(b)) r = {b, o.getSExtValue(), true, true};
    else { SmallVector<const Value*, 4> ob; getUnderlyingObjects(p, ob, nullptr, 0); for (auto* x : ob) if (owned(x)) { r.obj = r.mine && r.obj != x ? nullptr : x; r.mine = true; } } return PL[p] = r; }
  void put(const Place& q, int64_t at, unsigned c) { if (!(c & (FRAME | BACK))) return; if (q.known) Mem[{q.obj, q.off + at}] |= c; else MemAll[q.obj] |= c; }
  unsigned take(const Place& q, int64_t at, int64_t n) { // class of n bytes there
    if (MemAll.count(nullptr)) return BACK; if (!q.obj) return Mem.empty() && MemAll.empty() ? HEAP : BACK; if (MemAll.count(q.obj)) return BACK;
    auto it = Mem.lower_bound({q.obj, q.known ? q.off + at - 3 : INT64_MIN}); return it != Mem.end() && it->first.first == q.obj && (!q.known || it->first.second < q.off + at + n) ? BACK : HEAP; }
  // guest memory at an address that may be in the frame: what is read there may be a frame address too, and what is written may land in the frame
  std::map<Value*, std::pair<bool, SmallVector<Value*, 4>>> Ix;
  bool wild(Value* p) { auto it = Ix.find(p); if (it == Ix.end()) { auto& e = Ix[p]; e.first = false; std::set<Value*> seen; SmallVector<Value*, 8> S{p}; bool guest = false; SmallVector<Value*, 4> ix; bool cst = false;
      while (!S.empty()) { Value* q = S.pop_back_val(); if (!seen.insert(q).second) continue; if (q == M) { guest = true; continue; } if (auto* h = dyn_cast<PHINode>(q)) { for (Value* v : h->incoming_values()) S.push_back(v); continue; } if (auto* h = dyn_cast<SelectInst>(q)) { S.push_back(h->getTrueValue()); S.push_back(h->getFalseValue()); continue; }
        if (auto* h = dyn_cast<GEPOperator>(q)) { APInt o(64, 0); SmallMapVector<Value*, APInt, 4> vo; if (h->collectOffset(DL, 64, vo, o)) cst |= inV(o.getZExtValue()); else cst = true; for (Use& u : h->indices()) if (!isa<Constant>(u)) ix.push_back(u.get()); S.push_back(h->getPointerOperand()); } }
      if (guest) { e.first = cst; e.second = ix; } it = Ix.find(p); }
    if (it->second.first) return true; for (Value* v : it->second.second) if (anyc(v) & (FRAME | BACK)) return true; return false; }
  bool dirty() { return !Mem.empty() || !MemAll.empty(); }
  unsigned calc(Instruction* I) {
    auto op = [&](unsigned k) { Value* o = I->getOperand(k); return isa<UndefValue>(o) ? two(HEAP, HEAP) : get2(o); };
    auto add = [](unsigned x, unsigned y) -> unsigned { if (!x || !y) return NONE; if (x == HEAP) return y; if (y == HEAP) return x; if (x == FRAME && y == BACK || y == FRAME && x == BACK) return FRAME; return (x | y) & BACK ? BACK : FRAME | HEAP; };
    Type* ty = I->getType(); const bool i32 = ty->isIntegerTy(32), i64 = ty->isIntegerTy(64);
    switch (I->getOpcode()) {
      case Instruction::Load: { const Place& q = place(I->getOperand(0)); if (!q.mine) return dirty() && DL.getTypeStoreSize(ty) >= 4 && wild(I->getOperand(0)) ? two(BACK, BACK) : two(HEAP); const uint64_t n = DL.getTypeStoreSize(ty); if (n <= 4) return two(n == 4 ? take(q, 0, 4) : HEAP); if (n == 8 && !ty->isVectorTy()) return two(take(q, 0, 4), take(q, 4, 4)); return blur(take(q, 0, n)); }
      case Instruction::ZExt: return i64 && I->getOperand(0)->getType()->isIntegerTy(32) ? two(op(0) & 7) & (op(0) & 7 ? 63 : 0) : two(HEAP);
      case Instruction::Trunc: return i32 && I->getOperand(0)->getType()->isIntegerTy(64) ? (op(0) & 7 ? two(op(0) & 7) : 0) : i32 ? blur(op(0)) : two(HEAP);
      case Instruction::SExt: return !op(0) ? NONE : all(op(0)) & (FRAME | BACK) ? two(BACK, BACK) : two(HEAP);
      case Instruction::Freeze: return op(0);
      case Instruction::BitCast: return I->getOperand(0)->getType()->isVectorTy() || ty->isVectorTy() ? blur(op(0)) : op(0);
      case Instruction::Shl: case Instruction::LShr: { auto* c = dyn_cast<ConstantInt>(I->getOperand(1)); if (!op(0)) return NONE; if (i64 && c && c->getZExtValue() == 32) return I->getOpcode() == Instruction::Shl ? two(HEAP, op(0) & 7) : two(op(0) >> 3); if (i64 && op(0) >> 3 & (FRAME | BACK)) return two(BACK, BACK); return two(HEAP); }
      case Instruction::Add: { if (!i32 && !i64) return two(HEAP); if (auto* c = dyn_cast<ConstantInt>(I->getOperand(1))) { const uint64_t n = i32 ? (uint32_t)(0u - (uint32_t)c->getZExtValue()) : 0 - c->getZExtValue(); if (inV(n)) return two(HEAP); } // address minus address
        const unsigned r = add(op(0) & 7, op(1) & 7); if (!r) return NONE; return i64 && (op(0) >> 3 | op(1) >> 3) & (FRAME | BACK) ? two(BACK, BACK) : two(r); }
      case Instruction::Or: { const unsigned x = op(0), y = op(1); if (!x || !y) return NONE; const unsigned a = add(x & 7, y & 7), b = i64 ? add(x >> 3 ? x >> 3 : HEAP, y >> 3 ? y >> 3 : HEAP) : (unsigned)HEAP; return a && b ? two(a, b) : NONE; }
      case Instruction::And: { const unsigned x = op(0), y = op(1); if (!x || !y) return NONE; if (auto* c = dyn_cast<ConstantInt>(I->getOperand(1))) { const uint64_t m = c->getZExtValue(); const unsigned a = (m & 0xffff0000u) == 0xffff0000u ? x & 7 : HEAP, b = i64 && (m >> 48) == 0xffff ? x >> 3 : HEAP; return two(a, b); }
        const unsigned r = (x | y) & (FRAME | BACK); return r || (x | y) >> 3 & (FRAME | BACK) ? two(BACK, i64 ? BACK : HEAP) : two(HEAP); }
      case Instruction::Sub: { const unsigned x = op(0) & 7, y = op(1) & 7; if (!x || !y) return NONE; if (i64 && (op(0) >> 3 | op(1) >> 3) & (FRAME | BACK)) return two(BACK, BACK); if (y == HEAP) return two(x); if (x == FRAME && y == FRAME) return two(HEAP); return two(x == HEAP && y == FRAME ? HEAP : BACK); }
      case Instruction::PHI: { unsigned r = 0; for (Value* o : cast<PHINode>(I)->incoming_values()) r |= get2(o); return r; }
      case Instruction::Select: return get2(I->getOperand(1)) | get2(I->getOperand(2));
      case Instruction::ExtractElement: case Instruction::InsertElement: case Instruction::ShuffleVector: { unsigned r = 0; for (Use& u : I->operands()) r |= get2(u.get()); return blur(r); }
      case Instruction::Call: { auto* c = cast<CallInst>(I); auto* n = dyn_cast<IntrinsicInst>(c); if (!n) { Function* f = c->getCalledFunction(); return f && f->getName() == "sh_load" && dirty() && anyc(c->getArgOperand(0)) & (FRAME | BACK) ? two(BACK, BACK) : two(HEAP); } switch (n->getIntrinsicID()) { case Intrinsic::umax: case Intrinsic::umin: case Intrinsic::smax: case Intrinsic::smin: return get2(c->getArgOperand(0)) | get2(c->getArgOperand(1)); default: { unsigned r = 0; for (Use& u : c->args()) if (!u->getType()->isPointerTy() && !u->getType()->isMetadataTy()) r |= get2(u.get()); return ty->isIntegerTy() || ty->isVectorTy() ? blur(r ? r : HEAP) : two(HEAP); } } }
      default: return two(HEAP); // arithmetic; also xor: the stack cookie
    }
  }
  void solve() {
    C.clear(); PL.clear(); Ix.clear(); Mem.clear(); MemAll.clear(); SmallVector<Instruction*, 256> L, S, O; for (BasicBlock* b : ReversePostOrderTraversal<Function*>(&F)) for (Instruction& I : *b) { if (!I.getType()->isVoidTy() && !I.getType()->isPointerTy()) L.push_back(&I); if (auto* t = dyn_cast<StoreInst>(&I)) { if (!t->getValueOperand()->getType()->isPointerTy()) { if (place(t->getPointerOperand()).mine) S.push_back(t); else if (getUnderlyingObject(t->getPointerOperand()) != F.getArg(0)) O.push_back(t); } } else if (auto* t = dyn_cast<MemTransferInst>(&I)) { if (place(t->getRawDest()).mine) S.push_back(t); else O.push_back(t); } else if (auto* c = dyn_cast<CallInst>(&I)) { if (Function* f = c->getCalledFunction()) if (f->getName() == "sh_store" || f->getName() == "sh_move") O.push_back(c); } }
    for (int n = 0; n < 60; n++) { bool ch = false; for (Instruction* I : L) { const unsigned r = calc(I) | (n > 40 ? get2(I) : 0); unsigned& q = C[I]; if (q != r) { q = r; ch = true; } }
      const size_t m0 = Mem.size() + MemAll.size(); for (Instruction* I : S) {
        if (auto* t = dyn_cast<StoreInst>(I)) { const Place q = place(t->getPointerOperand()); const unsigned c = get2(t->getValueOperand()); Type* ty = t->getValueOperand()->getType(); const uint64_t z = DL.getTypeStoreSize(ty); if (z < 4) continue; if (z == 4) put(q, 0, c & 7); else if (z == 8 && !ty->isVectorTy()) { put(q, 0, c & 7); put(q, 4, c >> 3); } else if (all(c) & (FRAME | BACK)) for (uint64_t k = 0; k < z; k += 4) put(q, k, BACK); }
        else { auto* t2 = cast<MemTransferInst>(I); const Place d = place(t2->getRawDest()), s = place(t2->getRawSource()); if (!s.mine) continue; auto* k = dyn_cast<ConstantInt>(t2->getLength()); if (!k || !s.known || !d.known) { if (take(s, 0, 1 << 20) & BACK) { Place u = d; u.known = false; put(u, 0, BACK); } continue; } for (int64_t o = 0; o < (int64_t)k->getZExtValue(); o += 4) put(d, o, take(s, o, 4)); } }
      if (!MemAll.count(Fr)) for (Instruction* I : O) { bool bad = false;
        if (auto* t = dyn_cast<StoreInst>(I)) bad = anyc(t->getValueOperand()) & (FRAME | BACK) && wild(t->getPointerOperand());
        else if (auto* t = dyn_cast<MemTransferInst>(I)) bad = dirty() && wild(t->getRawDest()) && (place(t->getRawSource()).mine || wild(t->getRawSource()));
        else { auto* c = cast<CallInst>(I); const unsigned a = anyc(c->getArgOperand(0)), b = anyc(c->getArgOperand(1)); bad = c->getCalledFunction()->getName() == "sh_store" ? a & (FRAME | BACK) && b & (FRAME | BACK) : dirty() && a & (FRAME | BACK) && b & (FRAME | BACK); }
        if (bad) { MemAll[Fr] = BACK; break; } }
      if (!ch && m0 == Mem.size() + MemAll.size()) return; }
    for (Instruction* I : L) C[I] = two(BACK, BACK); MemAll[nullptr] = BACK;
  }
  Value* at(IRBuilder<>& B, int64_t off) { return B.CreateGEP(B.getInt8Ty(), Fr, B.getInt64(off)); }
  // host pointer for an integer guest address; one that can be either kind is followed back to where the two meet. null = not possible
  bool can(Value* v, std::set<Value*>& seen) {
    if (get(v) & BACK) return false; if (get(v) != 3) return true; if (!seen.insert(v).second) return true; auto* I = dyn_cast<Instruction>(v); if (!I) return false;
    if (auto* p = dyn_cast<PHINode>(v)) { for (Value* o : p->incoming_values()) if (!can(o, seen)) return false; return true; }
    if (auto* q = dyn_cast<SelectInst>(v)) return can(q->getTrueValue(), seen) && can(q->getFalseValue(), seen);
    if (isa<ZExtInst>(v)) return can(I->getOperand(0), seen);
    if (plus(I)) { const unsigned a = get(I->getOperand(0)), b = get(I->getOperand(1)); return b == HEAP ? can(I->getOperand(0), seen) : a == HEAP && can(I->getOperand(1), seen); }
    return false;
  }
  static bool plus(Instruction* I) { if (I->getOpcode() == Instruction::Add) return true; auto* o = dyn_cast<PossiblyDisjointInst>(I); return o && o->isDisjoint(); }
  Value* mk(Value* v, Instruction* where) {
    IRBuilder<> B(where);
    if (auto* c = dyn_cast<ConstantInt>(v)) if (get(v) == FRAME) return at(B, (int64_t)(c->getZExtValue() - LO));
    if (get(v) == HEAP || get(v) == NONE) { Value* w = v->getType()->isIntegerTy(64) ? v : B.CreateZExt(v, B.getInt64Ty()); return B.CreateGEP(B.getInt8Ty(), M, w); }
    if (auto* z = dyn_cast<ZExtInst>(v)) return mk(z->getOperand(0), where);
    auto it = P.find(v); if (it != P.end()) return it->second;
    if (auto* p = dyn_cast<PHINode>(v)) {
      auto* q = PHINode::Create(B.getPtrTy(), p->getNumIncomingValues(), "fp", p->getIterator()); P[v] = q;
      std::map<BasicBlock*, Value*> done;
      for (unsigned i = 0; i < p->getNumIncomingValues(); i++) { BasicBlock* b = p->getIncomingBlock(i); Value* o = p->getIncomingValue(i); Value*& d = done[b]; if (!d) d = isa<UndefValue>(o) ? (Value*)PoisonValue::get(B.getPtrTy()) : mk(o, b->getTerminator()); q->addIncoming(d, b); }
      return q;
    }
    auto* I = cast<Instruction>(v); IRBuilder<> D(I->getNextNode());
    Value* r = nullptr;
    if (auto* s = dyn_cast<SelectInst>(v)) r = D.CreateSelect(s->getCondition(), mk(s->getTrueValue(), I), mk(s->getFalseValue(), I));
    else if (plus(I)) { Value *a = I->getOperand(0), *b = I->getOperand(1); if (get(a) == HEAP) std::swap(a, b); if (get(b) == HEAP) r = D.CreateGEP(D.getInt8Ty(), mk(a, I), D.CreateSExt(b, D.getInt64Ty())); }
    if (!r) { if (get(v) == 3 || get(v) & BACK) { errs() << "mk " << get(v) << *v << "\n"; report_fatal_error("mk"); } fellback = true; if (getenv("DBG")) errs() << "fallback " << *v << "\n"; r = D.CreateGEP(D.getInt8Ty(), Fr, D.CreateSub(D.CreateZExt(v, D.getInt64Ty()), D.getInt64(LO))); }
    return P[v] = r;
  }
  bool fellback = false, mixedDone = false;
  bool based(Value* p, int64_t& k, SmallVectorImpl<std::pair<Value*, int64_t>>& dyn, Value* M0 = nullptr) { // p = M + k + sum(idx*scale)
    if (!M0) M0 = M; k = 0; for (;;) {
      if (p == M0) return true; auto* g = dyn_cast<GEPOperator>(p); if (!g || g->getType()->isVectorTy()) return false;
      SmallMapVector<Value*, APInt, 4> vo; APInt c(64, 0); if (!g->collectOffset(DL, 64, vo, c)) return false;
      k += c.getSExtValue(); for (auto& x : vo) dyn.push_back({x.first, x.second.getSExtValue()}); p = g->getPointerOperand(); }
  }
  bool rewrite() {
    bool ch = false; solve(); P.clear(); SmallVector<Instruction*, 256> W; for (Instruction& I : instructions(F)) W.push_back(&I);
    LLVMContext& X = F.getContext();
    for (Instruction* I : W) {
      if (auto* g = dyn_cast<GetElementPtrInst>(I)) {
        if (g->use_empty()) continue; int64_t k; SmallVector<std::pair<Value*, int64_t>, 4> dyn; if (!based(g, k, dyn)) { dyn.clear(); if (!based(g, k, dyn, Fr) || dyn.size() != 1 || dyn[0].second != 1 || cls(dyn[0].first) != FRAME || isa<Constant>(dyn[0].first)) continue; IRBuilder<> B(g); fellback = false; Value* q = mk(dyn[0].first, g); if (fellback) continue; g->replaceAllUsesWith(B.CreateGEP(B.getInt8Ty(), q, B.getInt64(k + (int64_t)LO))); ch = true; moved++; continue; }
        Value* base = nullptr; int fi = -1; bool mixed = false;
        for (unsigned i = 0; i < dyn.size(); i++) { const unsigned c = cls(dyn[i].first); if (!(c & FRAME)) continue; std::set<Value*> seen; if (fi < 0 && dyn[i].second == 1 && can(dyn[i].first, seen)) fi = i; else mixed = true; }
        if (mixed) continue; IRBuilder<> B(g);
        if (fi >= 0 && !inV((uint64_t)k)) { base = mk(dyn[fi].first, g); if (k) base = B.CreateGEP(B.getInt8Ty(), base, B.getInt64(k)); }
        else if (fi < 0 && inV((uint64_t)k)) base = at(B, k - (int64_t)LO);
        else continue;
        for (unsigned i = 0; i < dyn.size(); i++) if ((int)i != fi) base = B.CreateGEP(B.getInt8Ty(), base, B.CreateMul(dyn[i].first, B.getInt64(dyn[i].second)));
        g->replaceAllUsesWith(base); ch = true; moved++; continue;
      }
      auto* c = dyn_cast<CallInst>(I); Function* f = c ? c->getCalledFunction() : nullptr; if (!f) continue; StringRef n = f->getName(); IRBuilder<> B(c);
      if ((n == "sh_load" || n == "sh_store") && cls(c->getArgOperand(0)) == 3) { // either kind: decide while running
        const bool L = n == "sh_load"; auto* z = dyn_cast<ConstantInt>(c->getArgOperand(L ? 1 : 2)); if (!z) continue; Value* a = c->getArgOperand(0); Value* off = B.CreateSub(a, B.getInt32((uint32_t)LO)); Value* q = B.CreateICmpULT(off, B.getInt32((uint32_t)(HI - LO)));
        std::set<Value*> seen; if (!can(a, seen)) continue; Value* hp = mk(a, c); (void)hp; Instruction *t, *e; SplitBlockAndInsertIfThenElse(q, c->getIterator(), &t, &e); IRBuilder<> X1(t), X2(e); Value* fp = X1.CreateGEP(X1.getInt8Ty(), Fr, X1.CreateZExt(off, X1.getInt64Ty())); Type* ty = X1.getIntNTy(8 * z->getZExtValue());
        if (L) { Value* v1 = X1.CreateZExt(X1.CreateAlignedLoad(ty, fp, Align(1)), X1.getInt64Ty()); Value* v2 = X2.CreateCall(f, {X2.CreateCall(real(), {a}), z}); IRBuilder<> B3(c); auto* ph = B3.CreatePHI(B3.getInt64Ty(), 2); ph->addIncoming(v1, t->getParent()); ph->addIncoming(v2, e->getParent()); c->replaceAllUsesWith(ph); }
        else { X1.CreateAlignedStore(X1.CreateTrunc(c->getArgOperand(1), ty), fp, Align(1)); X2.CreateCall(f, {X2.CreateCall(real(), {a}), c->getArgOperand(1), z}); }
        c->eraseFromParent(); ch = true; moved++; mixedDone = true; continue; }
      if (n == "sh_load" && cls(c->getArgOperand(0)) == FRAME) { auto* z = dyn_cast<ConstantInt>(c->getArgOperand(1)); if (!z) continue;
        Value* v = B.CreateZExt(B.CreateAlignedLoad(B.getIntNTy(8 * z->getZExtValue()), mk(c->getArgOperand(0), c), Align(1)), B.getInt64Ty()); c->replaceAllUsesWith(v); c->eraseFromParent(); ch = true; moved++; }
      else if (n == "sh_store" && cls(c->getArgOperand(0)) == FRAME) { auto* z = dyn_cast<ConstantInt>(c->getArgOperand(2)); if (!z) continue;
        B.CreateAlignedStore(B.CreateTrunc(c->getArgOperand(1), B.getIntNTy(8 * z->getZExtValue())), mk(c->getArgOperand(0), c), Align(1)); c->eraseFromParent(); ch = true; moved++; }
      else if (n == "sh_fill" && cls(c->getArgOperand(0)) == FRAME) { auto* v = dyn_cast<ConstantInt>(c->getArgOperand(1)); auto* z = dyn_cast<ConstantInt>(c->getArgOperand(2)); Value* p = mk(c->getArgOperand(0), c);
        if (v && (uint32_t)v->getZExtValue() == (v->getZExtValue() & 255) * 0x01010101u) B.CreateMemSet(p, B.getInt8(v->getZExtValue() & 255), B.CreateShl(B.CreateZExt(c->getArgOperand(2), B.getInt64Ty()), 2), Align(1));
        else if (z && z->getZExtValue() <= 256) { for (unsigned i = 0; i < z->getZExtValue(); i++) B.CreateAlignedStore(c->getArgOperand(1), B.CreateGEP(B.getInt8Ty(), p, B.getInt64(4 * i)), Align(1)); } else continue;
        c->eraseFromParent(); ch = true; moved++; }
      else if (n == "sh_move") { Value *d = c->getArgOperand(0), *s = c->getArgOperand(1); const unsigned a = cls(d), b = cls(s); if (!((a | b) & FRAME) || a == 3 || b == 3) continue; auto* z = dyn_cast<ConstantInt>(c->getArgOperand(2));
        if (a == FRAME && b == FRAME) B.CreateMemMove(mk(d, c), Align(1), mk(s, c), Align(1), B.CreateZExt(c->getArgOperand(2), B.getInt64Ty()));
        else { if (!z || z->getZExtValue() > 1024) continue; const unsigned len = z->getZExtValue(); FunctionCallee ld = F.getParent()->getOrInsertFunction("sh_load", B.getInt64Ty(), B.getInt32Ty(), B.getInt32Ty()), st = F.getParent()->getOrInsertFunction("sh_store", B.getVoidTy(), B.getInt32Ty(), B.getInt64Ty(), B.getInt32Ty());
          SmallVector<std::pair<unsigned, Value*>, 64> vals; // all reads first: the regions are in different objects, so the order does not matter
          for (unsigned o = 0; o < len;) { const unsigned w = len - o >= 4 ? 4 : 1; if (b == FRAME) vals.push_back({o, B.CreateZExt(B.CreateAlignedLoad(B.getIntNTy(8 * w), B.CreateGEP(B.getInt8Ty(), mk(s, c), B.getInt64(o)), Align(1)), B.getInt64Ty())}); else vals.push_back({o, B.CreateCall(ld, {B.CreateAdd(s, B.getInt32(o)), B.getInt32(w)})}); o += w; }
          for (auto& x : vals) { const unsigned w = len - x.first >= 4 ? 4 : 1; if (a == FRAME) B.CreateAlignedStore(B.CreateTrunc(x.second, B.getIntNTy(8 * w)), B.CreateGEP(B.getInt8Ty(), mk(d, c), B.getInt64(x.first)), Align(1)); else B.CreateCall(st, {B.CreateAdd(d, B.getInt32(x.first)), x.second, B.getInt32(w)}); } }
        c->eraseFromParent(); ch = true; moved++; }
    }
    (void)X; return ch;
  }
  Function* touchf(bool w) { auto* f = cast<Function>(F.getParent()->getOrInsertFunction(w ? "odin_touch_w" : "odin_touch_r", FunctionType::get(Type::getVoidTy(F.getContext()), {PointerType::get(F.getContext(), 0)}, false)).getCallee()); f->setMemoryEffects(MemoryEffects::argMemOnly(w ? ModRefInfo::ModRef : ModRefInfo::Ref) | MemoryEffects::inaccessibleMemOnly()); f->setDoesNotThrow(); f->addFnAttr(Attribute::WillReturn); f->addParamAttr(0, Attribute::getWithCaptureInfo(F.getContext(), CaptureInfo::none())); return f; }
  bool isTouch(Instruction* I) { auto* c = dyn_cast<CallInst>(I); return c && c->getCalledFunction() && c->getCalledFunction()->getName().starts_with("odin_touch_"); }
  int touched = 0; std::string first;
  void untouch() { SmallVector<Instruction*, 64> W; for (Instruction& I : instructions(F)) if (isTouch(&I)) W.push_back(&I); for (auto* I : W) I->eraseFromParent(); }
  bool open(Value* p) { // a guest memory access whose address may be in the frame
    int64_t k; SmallVector<std::pair<Value*, int64_t>, 4> dyn; if (getUnderlyingObject(p, 0) != M) { SmallVector<const Value*, 4> ob; getUnderlyingObjects(p, ob, nullptr, 0); bool g = false; for (auto* x : ob) g |= x == M; if (!g) return false; std::set<Value*> seen; SmallVector<Value*, 8> S{p}; while (!S.empty()) { Value* q = S.pop_back_val(); if (!seen.insert(q).second) continue; if (auto* h = dyn_cast<PHINode>(q)) { for (Value* v : h->incoming_values()) S.push_back(v); continue; } if (auto* h = dyn_cast<SelectInst>(q)) { S.push_back(h->getTrueValue()); S.push_back(h->getFalseValue()); continue; } if (auto* h = dyn_cast<GEPOperator>(q)) { for (Use& u : h->indices()) if (!isa<Constant>(u) && anyc(u.get()) & (FRAME | BACK) && getUnderlyingObject(h, 0) == M) return true; S.push_back(h->getPointerOperand()); } } return false; }
    if (!based(p, k, dyn)) { for (Value* q = p; auto* g = dyn_cast<GEPOperator>(q); q = g->getPointerOperand()) for (Use& u : g->indices()) if (anyc(u.get()) & (FRAME | BACK)) return true; return !isa<GEPOperator>(p) && p != M; }
    if (inV((uint64_t)k)) return true; for (auto& x : dyn) if (anyc(x.first) & (FRAME | BACK)) return true; return false; }
  void touch() {
    solve(); touched = 0; first.clear(); SmallVector<std::pair<Instruction*, bool>, 64> W;
    for (Instruction& I : instructions(F)) { bool r = false, w = false;
      if (auto* l = dyn_cast<LoadInst>(&I)) r = open(l->getPointerOperand()); else if (auto* t = dyn_cast<StoreInst>(&I)) w = open(t->getPointerOperand());
      else if (auto* t = dyn_cast<MemIntrinsic>(&I)) { w = open(t->getRawDest()); if (auto* q = dyn_cast<MemTransferInst>(t)) r = open(q->getRawSource()); }
      else if (auto* c = dyn_cast<CallInst>(&I)) { Function* f = c->getCalledFunction(); if (!f) continue; StringRef n = f->getName(); auto a = [&](int k) { return (anyc(c->getArgOperand(k)) & (FRAME | BACK)) != 0; }; if (n == "sh_load") r = a(0); else if (n == "sh_store" || n == "sh_fill") w = a(0); else if (n == "sh_move") { w = a(0); r = a(1); } }
      if (r || w) { W.push_back({&I, w}); if (first.empty()) { raw_string_ostream O(first); O << I; } } }
    for (auto& x : W) { CallInst::Create(touchf(x.second), {Fr}, "", x.first->getIterator()); touched++; }
  }
  bool split() { // 8-byte moves become two 4-byte ones, so that a value written in halves can be followed
    bool ch = false; SmallVector<Instruction*, 64> W; for (Instruction& I : instructions(F)) if (isa<LoadInst>(I) || isa<StoreInst>(I)) W.push_back(&I);
    for (Instruction* I : W) { auto* l = dyn_cast<LoadInst>(I); auto* t = dyn_cast<StoreInst>(I); Value* p = l ? l->getPointerOperand() : t->getPointerOperand(); Type* ty = l ? l->getType() : t->getValueOperand()->getType();
      if (!(ty->isIntegerTy(64) || ty->isDoubleTy())) continue; APInt o(64, 0); if (p->stripAndAccumulateConstantOffsets(DL, o, true) != Fr) continue; IRBuilder<> B(I); Value* p2 = B.CreateGEP(B.getInt8Ty(), p, B.getInt64(4)); Type *i4 = B.getInt32Ty(), *i8 = B.getInt64Ty();
      if (l) { Value* a = B.CreateZExt(B.CreateAlignedLoad(i4, p, Align(1)), i8); Value* b = B.CreateShl(B.CreateZExt(B.CreateAlignedLoad(i4, p2, Align(1)), i8), 32); Value* v = B.CreateOr(a, b); if (ty->isDoubleTy()) v = B.CreateBitCast(v, ty); l->replaceAllUsesWith(v); }
      else { Value* v = t->getValueOperand(); if (ty->isDoubleTy()) v = B.CreateBitCast(v, i8); B.CreateAlignedStore(B.CreateTrunc(v, i4), p, Align(1)); B.CreateAlignedStore(B.CreateTrunc(B.CreateLShr(v, 32), i4), p2, Align(1)); }
      I->eraseFromParent(); ch = true; }
    return ch; }
  // Registers that still hold a frame address when the function returns are left-overs, and so is the exception record address kept at fs:[0] while the
  // function runs: both get the real address, as with the original code.
  bool isFs(Value* a) { // guest address = c->fs
    if (auto* z = dyn_cast<ZExtInst>(a)) a = z->getOperand(0); auto* l = dyn_cast<LoadInst>(a); if (!l) return false; APInt o(64, 0); Value* b = l->getPointerOperand()->stripAndAccumulateConstantOffsets(DL, o, true); return b == F.getArg(0) && o == 32; }
  void leave() {
    solve(); SmallVector<Use*, 16> W;
    for (Instruction& I : instructions(F)) {
      if (auto* t = dyn_cast<StoreInst>(&I)) { if (!t->getValueOperand()->getType()->isIntegerTy(32) || !(cls(t->getValueOperand()) & FRAME)) continue; int64_t k; SmallVector<std::pair<Value*, int64_t>, 4> dyn;
        if (getUnderlyingObject(t->getPointerOperand()) == F.getArg(0) || (based(t->getPointerOperand(), k, dyn) && !k && dyn.size() == 1 && isFs(dyn[0].first))) W.push_back(&t->getOperandUse(0)); }
      if (auto* c = dyn_cast<CallInst>(&I)) if (Function* f = c->getCalledFunction()) if (f->getName() == "sh_store" && (cls(c->getArgOperand(1)) & FRAME) && isFs(c->getArgOperand(0))) W.push_back(&c->getArgOperandUse(1));
    }
    if (W.empty()) return; IRBuilder<> E(&*F.getEntryBlock().getFirstInsertionPt()); Value* D = E.CreateSub(E.CreateLoad(E.getInt32Ty(), E.CreateGEP(E.getInt8Ty(), F.getArg(0), E.getInt64(16))), E.getInt32((uint32_t)VTOP));
    for (Use* u : W) { IRBuilder<> B(cast<Instruction>(u->getUser())); const unsigned c = cls(u->get()); Value* v = u->get(); Type* ty = v->getType(); v = B.CreateTrunc(v, B.getInt32Ty()); Value* r = B.CreateAdd(v, D);
      if (c != FRAME) r = B.CreateSelect(B.CreateICmpULT(B.CreateSub(v, B.getInt32((uint32_t)LO)), B.getInt32((uint32_t)(HI - LO))), r, v); auto* X = CallInst::Create(real(), {r}, "", cast<Instruction>(u->getUser())->getIterator()); u->set(ty == X->getType() ? (Value*)X : B.CreateZExt(X, ty)); }
  }
  Function* real() { // a wall that keeps the translated value apart until the check is done
    auto* f = cast<Function>(F.getParent()->getOrInsertFunction("odin_real", FunctionType::get(Type::getInt32Ty(F.getContext()), {Type::getInt32Ty(F.getContext())}, false)).getCallee()); f->setDoesNotAccessMemory(); f->setDoesNotThrow(); f->addFnAttr(Attribute::WillReturn); return f; }
  static bool hasV(Constant* c) {
    if (auto* i = dyn_cast<ConstantInt>(c)) { const APInt& a = i->getValue(); if (a.getBitWidth() < 32) return false; for (unsigned k = 0; k + 32 <= a.getBitWidth(); k += 32) if (inV(a.extractBitsAsZExtValue(32, k))) return true; return false; }
    if (auto* d = dyn_cast<ConstantDataSequential>(c)) { if (d->getElementType()->isIntegerTy() && d->getElementType()->getIntegerBitWidth() >= 32) for (unsigned k = 0; k < d->getNumElements(); k++) if (inV(d->getElementAsInteger(k) & 0xffffffffu) || inV(d->getElementAsInteger(k) >> 32)) return true; if (d->getElementType()->isFloatTy()) for (unsigned k = 0; k < d->getNumElements(); k++) if (inV(d->getElementAsAPFloat(k).bitcastToAPInt().getZExtValue())) return true; return false; }
    if (auto* f = dyn_cast<ConstantFP>(c)) return f->getType()->isFloatTy() && inV(f->getValueAPF().bitcastToAPInt().getZExtValue());
    if (isa<GlobalValue>(c)) return false; for (Use& u : c->operands()) if (auto* k = dyn_cast<Constant>(u)) if (hasV(k)) return true; return false;
  }
  static bool isFrame(const Value* p, const std::set<const Value*>& A) { SmallVector<const Value*, 8> o; getUnderlyingObjects(p, o, nullptr, 0); if (o.empty()) return false; for (auto* x : o) if (!A.count(x) && !isa<UndefValue>(x)) return false; return true; }
  // A value read back from the frame may only be a frame address if a store of one is left at the same place.
  struct Slot { const Value* obj; int64_t off; uint64_t size; bool known; bool exact = true; }; ScalarEvolution* SE = nullptr;
  Slot slot(Value* p, uint64_t size) { APInt o(64, 0); Value* b = p->stripAndAccumulateConstantOffsets(DL, o, true); Value* u = const_cast<Value*>(getUnderlyingObject(p, 0)); if (b == u && isa<AllocaInst>(u)) return {u, o.getSExtValue(), size, true};
    if (SE && isa<AllocaInst>(u)) { const SCEV* d = SE->getMinusSCEV(SE->getSCEV(p), SE->getSCEV(u)); if (!isa<SCEVCouldNotCompute>(d)) { ConstantRange r = SE->getSignedRange(d); if (!r.isFullSet() && !r.isSignWrappedSet() && r.getSignedMin().sgt(-1000000) && r.getSignedMax().slt(1000000)) return {u, r.getSignedMin().getSExtValue(), (uint64_t)(r.getSignedMax().getSExtValue() - r.getSignedMin().getSExtValue()) + size, true, false}; } }
    return {u, 0, size, false, false}; }
  void slots(Value* p, uint64_t size, SmallVectorImpl<Slot>& out, std::set<Value*>& seen, int64_t add = 0) {
    if (!seen.insert(p).second && add == 0) return; const Slot s = slot(p, size); if (s.known || out.size() > 12) { Slot q = s; q.off += add; out.push_back(q); return; } APInt o(64, 0); Value* b = p->stripAndAccumulateConstantOffsets(DL, o, true); add += o.getSExtValue();
    if (auto* h = dyn_cast<PHINode>(b)) { if (add && seen.count(b)) { out.push_back(s); return; } seen.insert(b); for (Value* v : h->incoming_values()) { if (v == b) continue; if (seen.count(v) && !isa<Constant>(v)) { out.push_back({getUnderlyingObject(v, 0), 0, size, false, false}); continue; } slots(v, size, out, seen, add); } return; }
    if (auto* q = dyn_cast<SelectInst>(b)) { slots(q->getTrueValue(), size, out, seen, add); slots(q->getFalseValue(), size, out, seen, add); return; }
    out.push_back(s); }
  static bool meet(const Slot& a, const Slot& b) { if (isa<AllocaInst>(a.obj) && isa<AllocaInst>(b.obj) && a.obj != b.obj) return false; return !(a.known && b.known) || (a.off < b.off + (int64_t)b.size && b.off < a.off + (int64_t)a.size); }
  bool onlyFloat(Value* v, std::set<Value*>& seen) { // used in arithmetic only, never stored as it is
    if (!seen.insert(v).second) return true;
    for (User* u : v->users()) { auto* I = dyn_cast<Instruction>(u); if (!I) return false; if (isa<PHINode>(I) || isa<SelectInst>(I) || isa<InsertElementInst>(I) || isa<ExtractElementInst>(I) || isa<ShuffleVectorInst>(I)) { if (!onlyFloat(I, seen)) return false; continue; }
      if (isa<FCmpInst>(I) || isa<FPMathOperator>(I) || isa<FPExtInst>(I) || isa<FPTruncInst>(I) || isa<FPToSIInst>(I)) continue; if (isa<BitCastInst>(I)) { if (!onlyFloat(I, seen)) return false; continue; }
      if (auto* t = dyn_cast<StoreInst>(I)) if (getUnderlyingObject(t->getPointerOperand()) != t->getPointerOperand() && isa<AllocaInst>(getUnderlyingObject(t->getPointerOperand()))) return false; return false; }
    return true; }
  // final check: no frame address leaves the function, and nothing that is still read back from the frame can be one
  bool verify(const std::set<const Value*>& A) {
    solve(); std::string s; raw_string_ostream O(s); SmallVector<std::pair<Slot, Instruction*>, 16> left; auto bad = [&](const char* t, Instruction& I) { if (why.empty()) { O << t << ":" << I; why = O.str().substr(0, 220); } return false; };
    for (Instruction& I : instructions(F)) {
      if (auto* c = dyn_cast<CallBase>(&I)) if (Function* f = c->getCalledFunction()) if (f->getName() == "odin_noexti") return bad("indirect call", I);
      bool v = false; for (Use& u : I.operands()) { if (auto* k = dyn_cast<Constant>(u.get())) v |= hasV(k); else if (anyc(u.get()) & FRAME) v = true; }
      if (!v) continue;
      switch (I.getOpcode()) {
        case Instruction::ICmp: case Instruction::PHI: case Instruction::Select: case Instruction::Add: case Instruction::Sub: case Instruction::And: case Instruction::Or: case Instruction::ZExt: case Instruction::Trunc: case Instruction::Freeze: case Instruction::Xor: case Instruction::Shl: case Instruction::LShr: case Instruction::BitCast: continue;
        case Instruction::Store: { auto& t = cast<StoreInst>(I); if (isFrame(t.getPointerOperand(), A)) { left.push_back({slot(t.getPointerOperand(), DL.getTypeStoreSize(t.getValueOperand()->getType())), &I}); continue; } if (why.empty()) if (auto* T = dyn_cast<AllocaInst>(getUnderlyingObject(t.getPointerOperand()))) for (Instruction* n = &I; n; n = n->getNextNode()) if (auto* c = dyn_cast<CallInst>(n)) if (c->getCalledFunction() && !c->getCalledFunction()->isIntrinsic() && c->arg_size() && c->getArgOperand(0) == T) { O << "goes to " << c->getCalledFunction()->getName(); if (c->arg_size() > 2) O << " " << *c->getArgOperand(2); O << " slot " << slot(t.getPointerOperand(), 4).off << " |"; break; } return bad("stored", I); }
        case Instruction::GetElementPtr: return bad("late", I);
        case Instruction::Call: if (auto* c = cast<CallBase>(I).getCalledFunction()) if (c->getName() == "odin_real") continue; return bad("passed", I);
        default: return bad("used", I);
      }
    }
    if (F.getName().starts_with("PK_")) return true; // the comparison build only has to give the same results, and it shows if it does not
    // follow every such store forward until something else is written over it
    for (auto& [w0, at0] : left) for (int64_t o = 0; o < (w0.known && w0.exact ? (int64_t)w0.size : 1); o += 4) {
      Slot w = w0; if (w.known && w.exact) { w.off += o; w.size = std::min<uint64_t>(4, w0.size - o); }
      std::set<BasicBlock*> seen; SmallVector<Instruction*, 32> todo{at0->getNextNode()};
      while (!todo.empty()) { Instruction* n = todo.pop_back_val(); bool dead = false;
        for (; n; n = n->getNextNode()) {
          Value* rp = nullptr; uint64_t rs = 0; bool copy = false; if (auto* l = dyn_cast<LoadInst>(n)) { rp = l->getPointerOperand(); rs = DL.getTypeStoreSize(l->getType()); }
          if (auto* t = dyn_cast<MemTransferInst>(n)) { rp = t->getRawSource(); auto* k = dyn_cast<ConstantInt>(t->getLength()); rs = k ? k->getZExtValue() : 1u << 30; copy = true; }
          if (rp) { SmallVector<const Value*, 4> ob; getUnderlyingObjects(rp, ob, nullptr, 0); bool any = false; for (auto* x : ob) any |= A.count(x); if (any) { SmallVector<Slot, 8> qs; std::set<Value*> sq; slots(rp, rs, qs, sq); for (const Slot& q : qs) if (!(q.obj && !A.count(q.obj) && !isa<PHINode>(q.obj) && !isa<SelectInst>(q.obj)) && meet(q, w)) { std::set<Value*> sf; if (copy) return bad("may be copied", *n); if (!onlyFloat(n, sf)) { O << "[" << *at0 << " @" << w.off << "+" << w.size << (w.known ? "" : "?") << " vs " << q.off << "+" << q.size << (q.known ? "" : "?") << "] "; return bad("may come back", *n); } } } }
          Value* wp = nullptr; uint64_t ws = 0; if (auto* t = dyn_cast<StoreInst>(n)) { wp = t->getPointerOperand(); ws = DL.getTypeStoreSize(t->getValueOperand()->getType()); } else if (auto* t = dyn_cast<MemIntrinsic>(n)) { if (auto* k = dyn_cast<ConstantInt>(t->getLength())) { wp = t->getRawDest(); ws = k->getZExtValue(); } }
          if (wp && w.known && w.exact) { const Slot q = slot(wp, ws); if (q.known && q.exact && q.obj == w.obj && q.off <= w.off && q.off + (int64_t)q.size >= w.off + (int64_t)w.size) { dead = true; break; } }
          if (n->isTerminator()) for (BasicBlock* b : successors(n)) if (seen.insert(b).second) todo.push_back(&b->front());
        }
        (void)dead; }
    }
    return true;
  }
};
int main(int ac, char** av) {
  { const char* o[] = {"privopt", "-memdep-block-scan-limit=20000", "-memdep-block-number-limit=20000", "-gvn-max-num-deps=2000", "-dse-memoryssa-scanlimit=5000", "-dse-memoryssa-walklimit=5000", "-dse-memoryssa-partial-store-limit=50", "-earlycse-mssa-optimization-cap=50000", "-memssa-check-limit=2000", "-available-load-scan-limit=200", "-unroll-threshold=2500", "-unroll-full-max-count=64"}; cl::ParseCommandLineOptions(sizeof o / sizeof *o, o); }
  InitializeAllTargetInfos(); InitializeAllTargets(); InitializeAllTargetMCs(); LLVMContext X; SMDiagnostic E; auto M = parseIRFile(av[1], E, X); if (!M) { E.print("privopt", errs()); return 1; }
  std::string er; const Target* T = TargetRegistry::lookupTarget(M->getTargetTriple(), er); std::unique_ptr<TargetMachine> TM(T->createTargetMachine(M->getTargetTriple(), M->getTargetTriple().isAArch64() ? "cortex-a78" : "", "", TargetOptions(), Reloc::PIC_));
  LoopAnalysisManager LAM; FunctionAnalysisManager FAM; CGSCCAnalysisManager CAM; ModuleAnalysisManager MAM; PipelineTuningOptions PTO; PTO.LoopVectorization = PTO.SLPVectorization = false; PassBuilder PB(TM.get(), PTO);
  PB.registerModuleAnalyses(MAM); PB.registerCGSCCAnalyses(CAM); PB.registerFunctionAnalyses(FAM); PB.registerLoopAnalyses(LAM); PB.crossRegisterProxies(LAM, FAM, CAM, MAM);
  auto clean = [&](Function& F) { FunctionPassManager P = PB.buildFunctionSimplificationPipeline(OptimizationLevel::O2, ThinOrFullLTOPhase::None); PreservedAnalyses A = P.run(F, FAM); (void)A; FAM.clear(F, F.getName()); };
  auto* FT = FunctionType::get(PointerType::get(X, 0), {Type::getInt64Ty(X)}, false); Function* mkfr = Function::Create(FT, GlobalValue::ExternalLinkage, "odin_frame", *M);
  mkfr->setReturnDoesNotAlias(); mkfr->setDoesNotThrow(); mkfr->setMemoryEffects(MemoryEffects::inaccessibleMemOnly()); mkfr->addFnAttr(Attribute::WillReturn);
  for (auto [n, me] : {std::pair<const char*, MemoryEffects>{"sh_load", MemoryEffects::inaccessibleMemOnly(ModRefInfo::Ref)}, {"sh_store", MemoryEffects::inaccessibleMemOnly()}, {"sh_fill", MemoryEffects::inaccessibleMemOnly()}, {"sh_move", MemoryEffects::inaccessibleMemOnly()}}) if (Function* f = M->getFunction(n)) { f->setMemoryEffects(me); f->setDoesNotThrow(); f->addFnAttr(Attribute::WillReturn); }
  SmallVector<Function*, 64> L; for (Function& F : *M) if (!F.isDeclaration() && (F.getName().starts_with("P_") || F.getName().starts_with("PK_"))) L.push_back(&F);
  auto look = [&](Function* F, Value* Fr, const char* t, int r) { if (!getenv("DBG")) return; for (Instruction& I : instructions(*F)) if (auto* g = dyn_cast<GetElementPtrInst>(&I)) if (g->getPointerOperand() == Fr) { APInt a(64, 0); if (g->accumulateConstantOffset(F->getDataLayout(), a) && (a.getSExtValue() < 0 || a.getSExtValue() >= (int64_t)(HI - LO))) { errs() << t << " " << r << " " << F->getName() << I << "\n"; for (User* u : g->users()) { errs() << "      " << *u << "\n"; Value* q = cast<Instruction>(u)->getOperand(cast<Instruction>(u)->getNumOperands() - 1); for (int k = 0; k < 5 && isa<Instruction>(q); k++) { errs() << "         " << *q << "\n"; q = cast<Instruction>(q)->getOperand(0); } } return; } } };
  auto dump = [&](Function* F, const char* t, int r) { if (!getenv("DUMP")) return; std::error_code e; raw_fd_ostream o("/tmp/d" + std::to_string(r) + t + ".ll", e); F->print(o); };
  int good = 0; for (Function* F : L) { if (const char* q = getenv("ONLY")) if (F->getName() != q) continue;
    Job J(*F); const unsigned n0 = F->getInstructionCount(); { IRBuilder<> B(&*F->getEntryBlock().getFirstInsertionPt()); J.Fr = B.CreateCall(mkfr, {B.getInt64(HI - LO)}); }
    int r = 0; for (; r < 24; r++) { const int t0 = J.touched; J.untouch(); bool ch = J.rewrite(); if (r < 4) ch |= J.split(); J.touch(); ch |= t0 != J.touched; dump(F, "a", r); look(F, J.Fr, "rewrite", r); clean(*F); { Value* q = nullptr; for (Instruction& I : instructions(*F)) if (auto* c = dyn_cast<CallInst>(&I)) if (c->getCalledFunction() == mkfr) q = c; look(F, q, "clean", r); } dump(F, "b", r); if (!ch && r) break; J.Fr = nullptr; for (Instruction& I : instructions(*F)) if (auto* c = dyn_cast<CallInst>(&I)) if (c->getCalledFunction() == mkfr) J.Fr = c; if (!J.Fr) { IRBuilder<> B(&*F->getEntryBlock().getFirstInsertionPt()); J.Fr = B.CreateCall(mkfr, {B.getInt64(HI - LO)}); } }
    if (J.touched) { J.why = "not resolved: " + std::to_string(J.touched) + J.first.substr(0, 150); J.untouch(); }
    J.leave(); clean(*F);
    // size of the part that is used, then a real local array
    CallInst* Fr = nullptr; for (Instruction& I : instructions(*F)) if (auto* c = dyn_cast<CallInst>(&I)) if (c->getCalledFunction() == mkfr) Fr = c;
    if (Fr) { int64_t lo = HI - LO, hi = 0; SmallVector<std::pair<Value*, int64_t>, 32> S{{Fr, 0}}; std::set<Value*> seen; while (!S.empty()) { auto [p, o] = S.pop_back_val(); if (!seen.insert(p).second) continue; for (User* u : p->users()) if (auto* g = dyn_cast<GEPOperator>(u)) { APInt a(64, 0); int64_t q = o; if (g->accumulateConstantOffset(J.DL, a)) { q += a.getSExtValue(); lo = std::min(lo, q); hi = std::max(hi, q); } S.push_back({g, q}); } }
      if (hi + (int64_t)LO >= (int64_t)ARGEND) J.why = "reads arguments past the copied ones"; if (lo > hi) lo = hi; lo &= ~15ll; IRBuilder<> B(Fr); auto* A = new AllocaInst(ArrayType::get(B.getInt8Ty(), HI - LO - lo), 0, nullptr, Align(16), "fr", F->getEntryBlock().begin()); B.CreateMemSet(A, B.getInt8(0xCC), HI - LO - lo, Align(16)); Value* p = B.CreateGEP(B.getInt8Ty(), A, B.getInt64(-lo)); Fr->replaceAllUsesWith(p); Fr->eraseFromParent(); clean(*F); clean(*F); }
    std::set<const Value*> A; uint64_t mem = 0; for (Instruction& I : F->getEntryBlock()) if (auto* a = dyn_cast<AllocaInst>(&I)) if (a->getName().starts_with("fr")) { A.insert(a); mem += a->getAllocationSize(J.DL)->getFixedValue(); }
    J.SE = &FAM.getResult<ScalarEvolutionAnalysis>(*F); const bool ok = J.why.empty() && J.verify(A); J.SE = nullptr; FAM.clear(*F, F->getName()); { SmallVector<CallInst*, 8> W; for (Instruction& I : instructions(*F)) if (auto* c = dyn_cast<CallInst>(&I)) if (c->getCalledFunction() && c->getCalledFunction()->getName() == "odin_real") W.push_back(c); for (auto* c : W) { c->replaceAllUsesWith(c->getArgOperand(0)); c->eraseFromParent(); } if (!W.empty()) clean(*F); } good += ok; unsigned ld = 0, st = 0; for (Instruction& I : instructions(*F)) { ld += isa<LoadInst>(I); st += isa<StoreInst>(I); }
    outs() << (ok ? "ok " : "no ") << F->getName() << " " << n0 << " -> " << F->getInstructionCount() << " rounds " << r << " moved " << J.moved << " frame " << mem << " load " << ld << " store " << st << (ok ? "" : "  | " + J.why) << "\n"; outs().flush();
  }
  outs() << "accepted " << good << " of " << L.size() << "\n"; if (verifyModule(*M, &errs())) return 2; std::error_code ec; raw_fd_ostream O(av[2], ec); WriteBitcodeToFile(*M, O); return 0;
}
