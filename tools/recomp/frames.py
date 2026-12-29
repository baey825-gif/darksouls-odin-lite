# SPDX-License-Identifier: GPL-3.0-only
# frames.py : recomp.py 가 만든 hot.inc 를 고쳐 써서, 고른 함수의 스택 틀을 지역 변수로 바꿀 수 있게 한다.
#   python frames.py <DARKSOULS.exe> <hot.inc 이 있는 폴더> <private.txt>
# 나오는 것: hot2.inc(부름 자리에 인자 수와 보존 레지스터를 적은 것), sel.inc(함수마다 어느 판을 쓸지). 게임 코드에서 나온 것이므로 배포하지 않는다.
# 실제로 틀을 없애는 일은 fast/privopt.cpp 가 한다. private.txt 에는 원래 함수와 결과를 대조해 통과한 것만 넣는다.
# Second step: marks calls with argument counts and preserved registers, so that privopt can move the guest stack frame into registers.
import re,sys,os,collections
if len(sys.argv)!=4: sys.exit('python frames.py <DARKSOULS.exe> <hot.inc 이 있는 폴더> <private.txt>')
import recomp as rc
import functools; rc.body=functools.lru_cache(None)(rc.body)
from recomp import body,Bad,X86_OP_IMM,X86_OP_REG,X86_OP_MEM,fo
D=sys.argv[2].rstrip('/')+'/'; t=open(D+'hot.inc',encoding='utf8').read()
ok={l.split('#')[0].strip() for l in open(sys.argv[3],encoding='utf8') if l.split('#')[0].strip()}
INLS=set(re.findall(r'^static INL void FN\(([0-9a-f]+)\)\(C\*restrict c,u8\*m\);',t,re.M)); NOI=set(re.findall(r'^HID void FN\(([0-9a-f]+)\)',t,re.M)); ROOTS=[m for m in re.findall(r'^ROOT\(([0-9a-f]+),',t,re.M)]
EXTVA={}
SAVED={'ebx':1,'ebp':2,'esi':4,'edi':8}
NARG={}
def info(g,memo={}):
    # (ret 가 치우는 바이트, 읽는 인자 칸 수, 부른 쪽 값을 그대로 돌려주는 레지스터 비트)
    if g in memo: return memo[g]
    try: S,jt=body(g)
    except Exception: memo[g]=None; return None
    rets={(i.operands[0].imm if i.operands else 0) for i in S.values() if i.mnemonic.startswith('ret')}
    tailj=any(i.mnemonic=='jmp' and i.address not in jt and (i.operands[0].type!=X86_OP_IMM) for i in S.values())
    if len(rets)!=1 or tailj: memo[g]=None; return None
    rn=rets.pop(); na=nx=rn//4; unk=False
    st={g:(0,None)}; todo=[g]
    while todo:
        a=todo.pop()
        while True:
            i=S[a]; e,b=st[a]; m=i.mnemonic; O=i.operands; n=i.reg_name
            for o in O:
                if o.type==X86_OP_MEM and o.mem.base:
                    r=n(o.mem.base)
                    if r=='ebp' and b is not None: off=b+o.mem.disp
                    elif r=='esp':
                        if e is None: unk=True; continue
                        off=e+o.mem.disp
                    else: continue
                    if off>=4: na=max(na,(off+max(o.size,4)-1)//4+(16 if m=='lea' else 0)); nx=max(nx,(off+max(o.size,4)-1)//4)
            if m=='push': e=None if e is None else e-4
            elif m=='pop':
                e=None if e is None else e+4
                if n(O[0].reg)=='ebp': b=None
            elif m=='leave': e=None if b is None else b+4; b=None
            elif m=='mov' and O[0].type==X86_OP_REG and n(O[0].reg)=='ebp': b=e if O[1].type==X86_OP_REG and n(O[1].reg)=='esp' else None
            elif m=='mov' and O[0].type==X86_OP_REG and n(O[0].reg)=='esp': e=b if O[1].type==X86_OP_REG and n(O[1].reg)=='ebp' else None
            elif m in('add','sub') and O[0].type==X86_OP_REG and n(O[0].reg)=='esp': e=(e+(O[1].imm if m=='add' else -O[1].imm)) if e is not None and O[1].type==X86_OP_IMM else None
            elif m in('and','lea') and O[0].type==X86_OP_REG and n(O[0].reg)=='esp': e=None
            elif O and O[0].type==X86_OP_REG and n(O[0].reg)=='ebp' and m not in('cmp','test','push'): b=None
            elif m=='call':
                if O[0].type==X86_OP_IMM:
                    c=O[0].imm&0xffffffff
                    if c in rc.NOPCALL: pass
                    elif c in rc.CHKSTK: e=None
                    else:
                        q=info2(c); e=None if e is None or q is None else e+q
                else: e=None
            q=[]
            if m.startswith('ret') or m=='int3': break
            if m=='jmp': q=jt.get(a) or [O[0].imm&0xffffffff]
            elif m[0]=='j': q=[a+i.size,O[0].imm&0xffffffff]
            else: q=[a+i.size]
            q=[z for z in q if z in S]
            for z in q[1:]:
                if z not in st: st[z]=(e,b); todo.append(z)
            if not q or q[0] in st: break
            a=q[0]; st[a]=(e,b)
    # 보존: 맨 처음 손대는 명령이 push 이고 pop 도 있으면(또는 아예 안 쓰면) 부른 쪽 값이 그대로다
    kp=0
    for r,bit in SAVED.items():
        L16={'ebx':('bx','bl','bh'),'ebp':('bp',),'esi':('si',),'edi':('di',)}[r]; first=None; pops=False; used=False
        for a in sorted(S):
            i=S[a]; w=re.findall(r'\b[a-z]+\b',i.op_str)
            hit=r in w or any(x in w for x in L16) or (r=='ebp' and i.mnemonic=='leave') or (r in('esi','edi') and i.mnemonic.startswith('rep'))
            if hit:
                used=True
                if first is None: first=i.mnemonic=='push'
                if i.mnemonic=='pop' or r=='ebp' and i.mnemonic=='leave': pops=True
        if not used or first and pops: kp|=bit
    if unk: na=max(na,8)
    memo[g]=(rn,na,kp); NARG[g]=nx; return memo[g]
def info2(g,memo={}):
    if g not in memo:
        try: S,_=body(g); r={(i.operands[0].imm if i.operands else 0) for i in S.values() if i.mnemonic.startswith('ret')}; memo[g]=r.pop() if len(r)==1 else None
        except Exception: memo[g]=None
    return memo[g]
VOL=('eax','ecx','edx'); SUB={x:r for r in VOL for x in (r,r[1:],r[1]+'l',r[1]+'h')}
def vol(g,memo={},depth=0):
    # (쓰기 전에 읽는 휘발 레지스터 집합, 손대는 휘발 레지스터 집합). 모르면 모두
    ALL=(frozenset(VOL),frozenset(VOL))
    if g in memo: return memo[g]
    if depth>25: return ALL
    memo[g]=ALL
    try: S,jt=body(g)
    except Exception: return ALL
    rd=set(); wr=set(); st={g:frozenset()}; todo=[g]
    while todo:
        a=todo.pop(); w=set(st[a]); i=S[a]; m=i.mnemonic; O=i.operands
        try: r_,w_=i.regs_access()
        except Exception: return ALL
        R={SUB[i.reg_name(x)] for x in r_ if i.reg_name(x) in SUB}; W={SUB[i.reg_name(x)] for x in w_ if i.reg_name(x) in SUB}; full={i.reg_name(x) for x in w_ if i.reg_name(x) in VOL}
        if m in('xor','sub') and len(O)==2 and O[0].type==X86_OP_REG and O[1].type==X86_OP_REG and O[0].reg==O[1].reg: R-={i.reg_name(O[0].reg)}
        if m=='call':
            if O[0].type==X86_OP_IMM:
                c=O[0].imm&0xffffffff
                if c in rc.NOPCALL or c in rc.INTR: q=(frozenset(VOL),frozenset(VOL))
                elif c in rc.CHKSTK: q=(frozenset(['eax']),frozenset(['eax']))
                else: q=vol(c,memo,depth+1)
            else: q=(frozenset(R|{'ecx'}),frozenset(VOL))
            R=set(q[0])|R; W=set(q[1]); full=W if len(q[1])==3 else set()
        rd|=R-w; wr|=W; w|=full
        if m.startswith('ret') or m=='int3': continue
        if m=='jmp':
            if a not in jt and O[0].type!=X86_OP_IMM: return ALL
            q=jt.get(a) or [O[0].imm&0xffffffff]
        elif m[0]=='j': q=[a+i.size,O[0].imm&0xffffffff]
        else: q=[a+i.size]
        for z in q:
            if z not in S:
                return ALL
            n=frozenset(w) if z not in st else st[z]&w
            if z not in st or n!=st[z]: st[z]=n; todo.append(z)
    memo[g]=(frozenset(rd),frozenset(wr)); return memo[g]
@functools.lru_cache(None)
def spstate(g):
    # 명령마다 esp, ebp 가 함수 시작 때 esp(esp0) 에서 얼마나 떨어져 있는지. ('E',n)=esp0+n, ('A',k,n)=((esp0+k)&~15)+n, ('O',)=들어올 때 ebp, None=모름
    S,jt=body(g); add=lambda v,n: None if v is None or v[0]=='O' else v[:-1]+(v[-1]+n,)
    st={g:(('E',0),('O',),None)}; todo=[g]; order=sorted(S); prev={b:a for a,b in zip(order,order[1:])}
    while todo:
        a=todo.pop(); e,b,x=st[a]; i=S[a]; m=i.mnemonic; O=i.operands; n=i.reg_name
        R=lambda k:n(O[k].reg) if len(O)>k and O[k].type==X86_OP_REG else None
        if m=='push': e=add(e,-4)
        elif m=='pop':
            e=add(e,4)
            if R(0)=='ebp': b=('O',)
            elif R(0)=='esp': e=None
        elif m=='leave': e=add(b,4); b=('O',)
        elif m in('add','sub') and R(0)=='esp': e=add(e,(O[1].imm if m=='add' else -O[1].imm)) if O[1].type==X86_OP_IMM else None
        elif m=='and' and R(0)=='esp': e=('A',e[1],0) if e and e[0]=='E' and O[1].type==X86_OP_IMM and O[1].imm&0xffffffff==0xfffffff0 else None
        elif m in('mov','lea') and R(0) in('esp','ebp'):
            v=None
            if m=='mov' and R(1)=='esp': v=e
            elif m=='mov' and R(1)=='ebp': v=b
            elif m=='mov' and R(1)=='ebx': v=x
            elif m=='lea' and O[1].mem.base and not O[1].mem.index: v=add({'esp':e,'ebp':b}.get(n(O[1].mem.base)),O[1].mem.disp)
            if R(0)=='esp': e=v
            else: b=v
        elif m=='call':
            if O[0].type==X86_OP_IMM:
                c=O[0].imm&0xffffffff
                if c in rc.NOPCALL or c in rc.INTR: pass
                elif c in rc.CHKSTK:
                    j=S.get(prev.get(a)); e=add(e,-j.operands[1].imm) if j is not None and j.mnemonic=='mov' and j.op_str.startswith('eax, ') and j.operands[1].type==X86_OP_IMM else None
                else: q=info2(c); e=None if q is None else add(e,q)
            else:
                q=EXKNOWN.get(a); e=None if q is None else add(e,q)
        elif R(0) in('esp','ebp') and m not in('cmp','test','fnstsw') and not m.startswith('j'):
            if R(0)=='esp': e=None
            else: b=None
        if m=='xchg' and R(1) in('esp','ebp'): e=b=None
        if m=='mov' and R(0)=='ebx': x=st[a][0] if R(1)=='esp' else None
        elif R(0) in('ebx','bx','bl','bh') and m not in('cmp','test','push') or m=='xchg' or m=='call' and x is not None and O[0].type==X86_OP_IMM and (O[0].imm&0xffffffff) in rc.INTR and False: x=None
        if m.startswith('ret') or m=='int3': continue
        if m=='jmp': q=jt.get(a) or ([O[0].imm&0xffffffff] if O[0].type==X86_OP_IMM else [])
        elif m[0]=='j': q=[a+i.size,O[0].imm&0xffffffff]
        else: q=[a+i.size]
        for z in q:
            if z not in S: continue
            if z not in st: st[z]=(e,b,x); todo.append(z)
            else:
                w=tuple(p if p==y else None for p,y in zip(st[z],(e,b,x)))
                if w!=st[z]: st[z]=w; todo.append(z)
    return st
EXKNOWN={}
R7=('ebx','ebp','esi','edi','eax','ecx','edx'); SUB7={}
for r in R7: SUB7[r]=r; SUB7[r[1:]]=r
for r in ('eax','ebx','ecx','edx'): SUB7[r[1]+'l']=r; SUB7[r[1]+'h']=r
WHY={}; PREV={}
def live(g,memo={},depth=0):
    # (부른 쪽이 준 값을 읽는 레지스터, 돌아올 때 그대로인 레지스터). 저장했다 되돌리는 push/pop 은 읽는 것이 아니다. 모르면 (모두, 없음)
    BADR=(frozenset(R7),frozenset())
    if g in memo: return memo[g]
    if depth>60: return BADR
    memo[g]=PREV.get(g,(frozenset(),frozenset(('ebx','ebp','esi','edi'))))
    try: S,jt=body(g); sp=spstate(g)
    except Exception: WHY[(g,'?')]=(g,'못 읽음'); memo[g]=BADR; return BADR
    rd=set(); keep=None; st={g:(frozenset(),())}; todo=[g]   # 상태: (바뀐 레지스터, ((저장 자리, 레지스터),...))
    add=lambda v,n: None if v is None or v[0]=='O' else v[:-1]+(v[-1]+n,)
    while todo:
        a=todo.pop(); w=set(st[a][0]); sv=dict(st[a][1]); i=S[a]; m=i.mnemonic; O=i.operands; e,b=sp.get(a,(None,None,None))[:2]; nm=i.reg_name
        try: r_,w_=i.regs_access()
        except Exception: memo[g]=BADR; return BADR
        R={SUB7[nm(x)] for x in r_ if nm(x) in SUB7}; W={SUB7[nm(x)] for x in w_ if nm(x) in SUB7}
        def use(rs,why=''):
            for x in rs:
                if x not in w and x not in rd: rd.add(x); WHY[(g,x)]=(a,why)
        if m in('xor','sub','pxor') and len(O)==2 and O[0].type==X86_OP_REG and O[1].type==X86_OP_REG and O[0].reg==O[1].reg: R-={nm(O[0].reg)}
        if m=='mov' and O[0].type==X86_OP_REG and O[1].type==X86_OP_REG and O[0].reg==O[1].reg: R=set(); W=set()
        if m in('or','and') and O[0].type==X86_OP_REG and O[1].type==X86_OP_IMM and O[1].imm&0xffffffff==(0xffffffff if m=='or' else 0): R=set()
        # 저장 자리를 다른 식으로 읽으면 읽은 것
        for o in O:
            if o.type==X86_OP_MEM and o.mem.base and sv:
                base={'esp':e,'ebp':b}.get(nm(o.mem.base),0)
                if base==0: continue
                if base is None or base[0]=='O': continue
                k=add(base,o.mem.disp)
                if m=='lea' or o.mem.index: continue
                for q in range(0,max(o.size,4),4):
                    x=sv.get(add(k,q))
                    if x:
                        if O[0] is o and m.startswith('mov'): sv.pop(add(k,q),None)
                        elif x not in rd: rd.add(x); WHY[(g,x)]=(a,'저장 자리를 읽음')
        if m=='push' and O[0].type==X86_OP_REG and nm(O[0].reg) in R7:
            x=nm(O[0].reg)
            if x not in w:
                if e is None: use([x],'push 자리 모름')
                else: sv[add(e,-4)]=x
            R=set(); W=set()
        elif m=='pop' and O[0].type==X86_OP_REG and nm(O[0].reg) in R7:
            x=nm(O[0].reg)
            if e is None:   # 자리는 모르지만 저장해 둔 것이면 짝이 맞는 pop 이다
                q=next((v for k,v in sv.items() if v==x),None); sv={k:v for k,v in sv.items() if v!=x}
            else: q=sv.pop(e,None)
            if q==x: w.discard(x)
            else:
                if q: rd.add(q); WHY[(g,q)]=(a,'다른 레지스터로 pop')
                w.add(x)
            R=set(); W=set()
        elif m=='leave':
            use(['ebp']) if 'ebp' not in w else None
            if b is not None and b[0]!='O' and sv.pop(b,None)=='ebp': w.discard('ebp')
            R=set(); W=set()
        elif m=='call':
            if O[0].type==X86_OP_IMM:
                c=O[0].imm&0xffffffff
                if c in rc.CHKSTK: q=(frozenset(['eax']),frozenset(R7)-{'eax'}); na=0
                elif c in rc.NOPCALL: q=(frozenset(['ecx']),frozenset(R7)); na=0
                elif c in rc.INTR: q=(frozenset(),frozenset(('ebx','ebp','esi','edi'))); na=3
                else:
                    q=live(c,memo,depth+1); f=info(c); na=NARG[c] if f else 4
            else: q=(frozenset(R|{'ecx'}),frozenset(('ebx','ebp','esi','edi'))); na=EXKNOWN[a]//4 if a in EXKNOWN else 1
            use(q[0],'부름 %s'%i.op_str)
            if e is not None:
                for z in range(na):
                    x=sv.get(add(e,4*z))
                    if x and x not in rd: rd.add(x); WHY[(g,x)]=(a,'인자로 넘김')
            W=set(R7)-q[1]; R=set()
        use(R,m)
        w|=W
        if m.startswith('ret') or m=='int3':
            if m!='int3': k=frozenset(R7)-w; keep=k if keep is None else keep&k
            continue
        if m=='jmp':
            if a not in jt and (O[0].type!=X86_OP_IMM or O[0].imm&0xffffffff not in S):   # 다른 함수로 넘어간다
                q=(frozenset(['ecx']),frozenset(('ebx','ebp','esi','edi'))) if O[0].type!=X86_OP_IMM else live(O[0].imm&0xffffffff,memo,depth+1)
                use(q[0],'넘어감 %s'%i.op_str); w|=set(R7)-q[1]; k=frozenset(R7)-w; keep=k if keep is None else keep&k; continue
            q=jt.get(a) or [O[0].imm&0xffffffff]
        elif m[0]=='j': q=[a+i.size,O[0].imm&0xffffffff]
        else: q=[a+i.size]
        n=(frozenset(w),tuple(sorted(sv.items(),key=str)))
        for z in q:
            if z not in S: memo[g]=BADR; WHY[(g,'?')]=(a,'밖으로'); return BADR
            if z not in st: st[z]=n; todo.append(z)
            else:
                o=st[z]; u=(o[0]|n[0],tuple(x for x in o[1] if x in n[1])); lost=[x for x in o[1]+n[1] if x not in u[1]]
                if u!=o: st[z]=u; todo.append(z)
    memo[g]=(frozenset(rd),keep if keep is not None else frozenset(R7)); return memo[g]
def settle(L):
    for k in range(4):
        m=live.__defaults__[0]; old=dict(PREV); PREV.clear(); PREV.update(m); m.clear()
        for g in L: live(g)
        if all(old.get(g)==m.get(g) for g in L): break
def kbits(g): # 아래 7비트 = 읽지 않음(0 을 넘긴다), 위 7비트(<<8) = 돌아올 때 그대로
    r,k=live(g); return sum((1<<n)*(x not in r)+(256<<n)*(x in k) for n,x in enumerate(R7))
def ex(v): return None if v is None else 'c->ebp' if v[0]=='O' else 'esp0+(%d)'%v[1] if v[0]=='E' else '((esp0+(%d))&0xfffffff0u)+(%d)'%(v[1],v[2])
def psp(st,a,y=[0,0]):
    if a not in st: return ''
    r=''
    for n,v in zip(('esp','ebp'),st[a]):
        y[v is None]+=1
        if v is not None and not(n=='ebp' and v[0]=='O'): r+='PSP(%s,%s,0x%xu)'%(n,ex(v),a)
    return r
def marks(m):
    g=m[1]; L=m[0].split('\n')
    try: st=spstate(int(g,16))
    except Exception as e: return m[0]
    hasbp=' ebp=c->ebp' in L[0] or ',ebp=c->ebp' in L[0]
    for k in range(1,len(L)-1):
        q=re.match(r'L([0-9a-f]+):;$',L[k])
        if q: a=int(q[1],16)
        elif L[k].startswith('{') and L[k].endswith('}'):
            q=re.search(r';S32\(A\(esp\),0x([0-9a-f]+)u\);(?:CALLN|FN|EXT2|EXTI2|if\()',L[k])
            if not q: continue
            a=int(q[1],16)
        else: continue
        r=psp(st,a)
        if not hasbp: r=re.sub(r'PSP\(ebp,.*?u\)','',r)
        L[k]+=r
    return '\n'.join(L)
def after(site):
    # 부른 다음 부른 쪽이 치우는 인자 칸 수
    i=next(rc.I86.disasm(rc.X[fo(site):fo(site)+16],site),None)
    if i is None: return 0
    if i.mnemonic=='add' and i.operands[0].type==X86_OP_REG and i.reg_name(i.operands[0].reg)=='esp' and i.operands[1].type==X86_OP_IMM: return i.operands[1].imm//4
    return 1 if i.mnemonic=='pop' and i.op_str=='ecx' else 0
nbad=collections.Counter()
def calln(m):
    ret,x=int(m[1],16),m[2]
    if x in INLS: return m[0]
    q=info(int(x,16))
    if q is None: nbad[x]+=1; return 'S32(A(esp),0x%xu);CALLN(%s,-1,0,0);'%(ret,x)
    return 'S32(A(esp),0x%xu);CALLN(%s,%d,%d,%d);'%(ret,x,max(q[1],after(ret)),q[0],kbits(int(x,16)))
def ext(m):
    ret,x=int(m[1],16),m[2]; q=info(int(x,16))
    if q is None: nbad[x]+=1; return 'S32(A(esp),0x%xu);EXT2(-1,0,0,&T,m,E_%s,'%(ret,x)
    return 'S32(A(esp),0x%xu);EXT2(%d,%d,%d,&T,m,E_%s,'%(ret,max(q[1],after(ret)),q[0],kbits(int(x,16)),x)
settle(sorted({int(x,16) for x in re.findall(r'EXT\(&T,m,E_([0-9a-f]+),',t)}|{int(x,16) for x in NOI})); t=re.sub(r'S32\(A\(esp\),0x([0-9a-f]+)u\);FN\(([0-9a-f]+)\)\(&T,m\);',calln,t)
t=re.sub(r'S32\(A\(esp\),0x([0-9a-f]+)u\);EXT\(&T,m,E_([0-9a-f]+),',ext,t)
def tab(m): return m[0] if m[1] in INLS else 'FT(%s)(&T,m);else '%m[1]
t=re.sub(r'FN\(([0-9a-f]+)\)\(&T,m\);else ',tab,t)
# 간접 부름: 검사용으로 컴파일된 코드(mov esi,esp ; push... ; call ; cmp esi,esp)만 인자 수를 확실히 안다
def exti(m):
    a=int(m[2],16); i=next(rc.I86.disasm(rc.X[fo(a):fo(a)+16],a)); j=next(rc.I86.disasm(rc.X[fo(a+i.size):fo(a+i.size)+16],a+i.size))
    if j.mnemonic!='cmp' or j.op_str!='esi, esp': return m[0]
    for back in range(6,90):
        L=[]; b=a-back
        if rc.X[fo(b):fo(b)+2]!=b'\x8b\xf4': continue
        L=list(rc.I86.disasm(rc.X[fo(b):fo(a)],b))
        if not L or L[0].op_str!='esi, esp' or L[-1].address+L[-1].size!=a or any(x.mnemonic in('call','ret') or x.mnemonic[0]=='j' for x in L): continue
        n=0
        for x in L[1:]:
            if x.mnemonic=='push': n+=1
            elif 'esp' in x.op_str and x.mnemonic in('sub','add','lea','mov') and x.op_str.startswith('esp'):
                if x.mnemonic=='sub' and x.operands[1].type==X86_OP_IMM: n+=x.operands[1].imm//4
                else: n=-1; break
        if n<0: continue
        EXKNOWN[a]=4*n; return 'EXTI2(%d,%d,0xf0f,&T,m,_t,%s,0x%xu)'%(n,4*n,m[1],a)
    return m[0]
t=re.sub(r'EXTI\(&T,m,_t,(-?\d+),0x([0-9a-f]+)u\)',exti,t); print('간접 부름 가운데 아는 것',t.count('EXTI2('),'모르는 것',t.count('EXTI('))
t=t.replace('T.rt=c->rt;','T.rt=c->rt;TD ')
# 옛 몸통: 새 판을 쓰는 것이면 빼고, 새 판 부품에서는 몸통으로 쓴다
P=[g for g in list(dict.fromkeys(ROOTS+sorted(NOI)))]; cand=[g for g in P if not ok or g in ok]
t=re.sub(r'^(?:static INL|NOINL) void FN\(([0-9a-f]+)\)\(C\*restrict c,u8\*m\)\{.*?\nout:[^\n]*$',marks,t,flags=re.M|re.S).replace('u32 cw=c->cw,sw=0;','u32 cw=c->cw,sw=0;PS0 '); print('스택 표시',psp.__defaults__[0],'(앎, 모름)')
size={}
for g in P:
    try: size[g]=len(body(int(g,16))[0])
    except Exception: size[g]=99999
BODY={m[1]:m[0] for m in re.finditer(r'^(?:static INL|NOINL) void FN\(([0-9a-f]+)\)\(C\*restrict c,u8\*m\)\{.*?\nout:[^\n]*$',t,re.M|re.S)}
CALLS={g:re.findall(r'(?:CALLN|FN)\(([0-9a-f]+)[,)]',b.split('\n',1)[1]) for g,b in BODY.items()}
LIM=int(os.environ.get('LIM','700'))
def noi(g): return g in NOI and size[g]<=LIM and 'EXTI(' not in BODY[g]
def deep(g,st=()):
    if g in st: return None
    r=len(BODY[g])/300
    for c in CALLS[g]:
        if c in INLS or noi(c):
            q=deep(c,st+(g,))
            if q is None: return None
            r+=q
    return r
PIN={g for g in NOI if noi(g) and deep(g) is not None}
big=sorted(((round(deep(g) or -1),g) for g in P if g in BODY),reverse=True)[:12]; print('안으로 넣는 것',len(PIN),'제일 큰 것',big)
def blk(m):
    k,g,rest=m[1],m[2],m[3]
    return '#if PART==%s&&!PV_%s\nNOINL void FN(%s)%s#endif\n#if defined PRIV&&(PRIV==PQ_%s||PI_%s)\nstatic INL void BN(%s)%s#endif\n'%(k,g,g,rest,g,g,g,rest)
t=re.sub(r'^#if PART==(\d)\nNOINL void FN\(([0-9a-f]+)\)(\(C\*restrict c,u8\*m\)\{.*?)^#endif\n',blk,t,flags=re.M|re.S)
t='#ifdef PRIV\n'+''.join('static INL void BN(%s)(C*restrict c,u8*m);\n'%g for g in sorted(PIN))+'#endif\n'+t
NP=int(os.environ.get('NP','12')); w=[0]*NP; part={}
for g in sorted(cand,key=lambda g:-size[g]): k=w.index(min(w)); part[g]=k; w[k]+=size[g]+60
o=open(D+'sel.inc','w',newline='\n')
for g in P:
    o.write('#define PI_%s %d\n'%(g,g in PIN)+'#define PV_%s %d\n#define PQ_%s %d\n#ifdef CHECK\n#define SEL_%s %s_%s\n#else\n#define SEL_%s %s_%s\n#endif\n'%(g,g in ok,g,part.get(g,-1),g,'PK' if g in ok else 'FK',g,g,'P' if g in ok else 'F',g))
o.write('HID void X_dummy(void);\n'+''.join('HID void P_%s(C*restrict,u8*);HID void PK_%s(C*restrict,u8*);\n'%(g,g) for g in cand)); o.close()
i=t.index('#if PART==0\nROOTDECL('); 
t=re.sub(r'CALLN\(([0-9a-f]+),',lambda m:'CALLB(%s,'%m[1] if m[1] in PIN else m[0],t[:i])+'#ifdef PRIV\n'+''.join('#if PRIV==%d\nPRIVFN(%s,%s)\n#endif\n'%(part[g],g,'BN' if g in NOI else 'FN') for g in cand)+'#endif\n'+t[i:]
open(D+'hot2.inc','w',encoding='utf8',newline='\n').write(t)
print('후보',len(cand),'조각',w,'부름 모르는 것',len(nbad),nbad.most_common(12),'CALLN',t.count('CALLN('),'EXT2',t.count('EXT2('))
