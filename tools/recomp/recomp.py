# SPDX-License-Identifier: GPL-3.0-only
# recomp.py : 고른 게임 함수(x86)를 C 로 옮긴다. 결과(hot.inc)는 게임 코드에서 나온 것이므로 배포하지 않는다.
#   python recomp.py <DARKSOULS.exe> <출력 hot.inc>
# Translates the listed guest functions (x86) to C. The output is derived from the game executable: do not distribute it.
# 필요한 것: python 3.10 이상, capstone 5, numpy
# 같은 폴더의 자료: functions.txt(옮길 함수의 시작 주소), samples.json(함수별 표본 수, 작은 함수를 끼워 넣을지 정할 때 씀),
#                   native.txt(Bonfire 실행부가 직접 만든 함수로 바꿔 둔 주소, 옮기지 않음)
import sys,struct,collections,json,re,os
import capstone
from capstone.x86 import *
if len(sys.argv)<3: sys.exit('python recomp.py <DARKSOULS.exe> <hot.inc>')
HERE=os.path.dirname(os.path.abspath(__file__))
X=open(sys.argv[1],'rb').read()
if X[:2]!=b'MZ': sys.exit('실행 파일이 아닙니다: '+sys.argv[1])
_pe,=struct.unpack_from('<I',X,60); _ns,=struct.unpack_from('<H',X,_pe+6); _so,=struct.unpack_from('<H',X,_pe+20); _base,=struct.unpack_from('<I',X,_pe+24+28)
SEC=[struct.unpack_from('<IIII',X,o+8) for o in range(_pe+24+_so,_pe+24+_so+40*_ns,40)]
def fo(va):
    r=va-_base
    for vs,v,rs,ro in SEC:
        if v<=r<v+rs: return ro+r-v
I86=capstone.Cs(capstone.CS_ARCH_X86,capstone.CS_MODE_32)
I86.detail=True
R32=['eax','ecx','edx','ebx','esp','ebp','esi','edi']
R16={'ax':'eax','cx':'ecx','dx':'edx','bx':'ebx','si':'esi','di':'edi','bp':'ebp','sp':'esp'}
R8L={'al':'eax','cl':'ecx','dl':'edx','bl':'ebx'}; R8H={'ah':'eax','ch':'ecx','dh':'edx','bh':'ebx'}
NOICALL=False
HINT={}
CRTEFF={0xac13f0:(1,0),0xac1800:(0,1),0xabf290:(-1,2),0xabf1a0:(-1,1)}
CRTEFF.update({g:(1,0) for g in(0xabda90,0xabefd0,0xabf250,0xac11f0,0xac1360,0xac1560,0xac16b0,0xac18c0,0xac23b0,0xac24e0,0xac5480,0xac55d0)})
CRTEFF.update({g:(0,1) for g in(0xac1230,0xac139c,0xac15a0,0xac16f0,0xac1900,0xac23f0,0xac2520,0xac54c0,0xac5610)})
INTR={0xac13f0:lambda s,d:'%s=__builtin_floor(LD(A(esp)));'%s.st(d+1),0xac1800:lambda s,d:'%s=__builtin_sqrt(%s);'%(s.st(d),s.st(d))}
CRTEFF.update({0xac131a:(-1,2),0xac152a:(-1,2),0xac1348:(0,1),0xac1352:(0,1),0xac1359:(0,1),0xabf1d6:(-1,1),0xac1036:(1,0),0xac0f58:(1,0)}) # atan2 fmod, sinh류, _ftol2, ceil floor
INTR[0xabf1d6]=lambda s,d:'{i64 _q=FI64(%s,0xc00);eax=(u32)_q;edx=(u32)(_q>>32);}'%s.st(d)
# 실수를 정수로(_ftol2_sse), memcpy·memmove, memset 은 바로 옮긴다 (대조도 할 수 있게 된다)
INTR[0xabf1a0]=lambda s,d:'if(L32(A(0x1410864u)))eax=TI(%s);else{i64 _q=FI64(%s,0xc00);eax=(u32)_q;edx=(u32)(_q>>32);}'%(s.st(d),s.st(d))
INTR[0xac0b20]=lambda s,d:'{u32 _d=L32(A(esp)),_s=L32(A(esp+4)),_n=L32(A(esp+8));MEMMOVE(_d,_s,_n);eax=_d;}'
INTR[0xabe860]=lambda s,d:'{u32 _d=L32(A(esp)),_v=L32(A(esp+4))&255,_n=L32(A(esp+8));MEMSET(_d,_v,_n);eax=_d;}'
INTR[0xabdf10]=INTR[0xac0b20]
CRTEFF.update({0xabdf10:(0,0),0xac0b20:(0,0),0xabe860:(0,0)})
NOPCALL={0xac6a98,0xac6a75}; CHKSTK={0xac19f0}
class Bad(Exception): pass
KEEP86={0xe272c0,0xf02720,0x546550,0xe41680,0xb642f0,0xd54b80,0xdccb40,0xf2d060,0xb6ad60} # 검사가 덜 됐거나 다르게 나온 까닭을 못 밝힌 것: 옮기지 않고 원래 코드를 부른다(합쳐서 표본의 0.7%)
NOROOT={0xacfb38,0xaca9c8,0xacaa0d,0xacfb80,0x660030} # 답을 ZF 로 주는 것, 예외 틀 세우기·걷기(부른 쪽 esp·ebp 를 바꾼다), fldcw 토막, 함수 중간(660030)
def start(g):
    # 함수 시작이 될 수 있는 자리인가: 앞이 ret, 채움, 돌아오지 않는 부름·뛰기로 끝나야 한다 (자료 속 숫자가 우연히 맞은 0x443265 거르기)
    b=X[fo(g)-6:fo(g)]
    return b[5] in(0xcc,0xc3,0x90) or b[3]==0xc2 or b[1] in(0xe8,0xe9) or b[4]==0xeb or b[0]==0xff and b[1]==0x25 or g&15==0
def tabn(S,a,i):
    # 점프 표 칸 수를 바로 앞의 cmp r,N / ja 로 안다. 모르면 None (표가 잇달아 있으면 뒤 표까지 읽어 가짜 갈래가 생긴다)
    P=[];p=a
    while len(P)<6:
        p=next((p-k for k in range(1,16) if p-k in S and S[p-k].size==k),None)
        if p is None: break
        P.append(S[p])
    q=lambda x:R16.get(x) or R8L.get(x) or x
    e=lambda j,o:q(j.reg_name(o.reg)) if o.type==X86_OP_REG else '%s+%s*%d+%d'%(j.reg_name(o.mem.base),j.reg_name(o.mem.index),o.mem.scale,o.mem.disp) if o.type==X86_OP_MEM else o.imm&0xffffffff
    r=q(i.reg_name(i.operands[0].mem.index)); bt=None
    for k,j in enumerate(P):
        m=j.mnemonic;O=j.operands
        if m in('ja','jae'):
            if k+1>=len(P) or P[k+1].mnemonic!='cmp' or e(P[k+1],P[k+1].operands[0])!=r: return None
            n=e(P[k+1],P[k+1].operands[1])
            if isinstance(n,str) and k+2<len(P) and P[k+2].mnemonic=='mov' and e(P[k+2],P[k+2].operands[0])==n: n=e(P[k+2],P[k+2].operands[1])
            if isinstance(n,str): return None
            n+=m=='ja'
            if not 0<n<=1024: return None
            return n if bt is None else max(X[fo(bt)+z] for z in range(n))+1
        if m=='movzx' and bt is None and O[1].type==X86_OP_MEM and O[1].size==1 and e(j,O[0])==r and fo(O[1].mem.disp&0xffffffff) and bool(O[1].mem.base)!=bool(O[1].mem.index):
            bt=O[1].mem.disp&0xffffffff; r=q(j.reg_name(O[1].mem.base or O[1].mem.index)); continue
        if m=='mov' and e(j,O[0])==r and O[1].type!=X86_OP_IMM: r=e(j,O[1]); continue
        if m[0]=='j' or m=='call' or m.startswith('ret') or O and m not in('cmp','test','push','fld','fcom','fcomp') and (e(j,O[0])==r or isinstance(r,str) and '*' in r and O[0].type!=X86_OP_REG): return None
    return None
def body(g):
    S={};todo=[g];jt={}
    while todo:
        a=todo.pop()
        while a not in S:
            if not fo(a): raise Bad('밖 %x'%a)
            i=next(I86.disasm(X[fo(a):fo(a)+16],a),None)
            if i is None: raise Bad('해독 %x'%a)
            S[a]=i; m=i.mnemonic
            if m[0]=='j':
                o=i.operands[0]
                if o.type==X86_OP_IMM:
                    if m!='jmp' or (o.imm&0xffffffff) not in INTR: todo.append(o.imm&0xffffffff)
                elif o.type==X86_OP_MEM and o.mem.index and not o.mem.base and o.mem.scale==4:
                    t=[];p=o.mem.disp&0xffffffff;N=tabn(S,a,i) or 256
                    while len(t)<N:
                        v=struct.unpack_from('<I',X,fo(p))[0]
                        if not(g-0x10000<v<g+0x40000) or p-(o.mem.disp&0xffffffff)>4 and v<0x401000: break
                        t.append(v);p+=4
                    if not t: raise Bad('빈 표')
                    jt[a]=t; todo+=t
                elif m!='jmp': raise Bad('점프 %x %s'%(a,i.op_str))
                # 그 밖의 간접 점프는 꼬리 부름으로 본다
                if m=='jmp': break
            if m.startswith('ret') or m=='int3': break
            a+=i.size
    return S,jt
class Fn:
    def __init__(s,g,P):
        s.g=g;s.P=P;s.S,s.jt=body(g);s.order=sorted(s.S);s.calls=set();s.ext=set();s.icall=False
        for a in s.order:
            i=s.S[a]
            if i.mnemonic=='call':
                o=i.operands[0]
                if o.type==X86_OP_IMM:
                    t=o.imm&0xffffffff
                    if t not in NOPCALL and t not in CHKSTK and t not in INTR: s.calls.add(t)
                else: s.icall=True
            elif i.mnemonic=='jmp' and s.tail(i): s.icall=True
        if s.icall and NOICALL: raise Bad('간접 부름')
        s.net=None;s.need=0;s.tabs={}
        for k,a in enumerate(s.order):
            i=s.S[a]
            if i.mnemonic=='call' and i.operands[0].type==X86_OP_REG:
                for b in reversed(s.order[max(0,k-3):k]):
                    j=s.S[b]
                    if j.mnemonic=='mov' and j.operands[0].type==X86_OP_REG and j.operands[0].reg==i.operands[0].reg and j.operands[1].type==X86_OP_MEM:
                        M=j.operands[1].mem
                        if M.index and not M.base and M.scale==4 and fo(M.disp&0xffffffff):
                            t=[];p=M.disp&0xffffffff
                            while len(t)<64:
                                v=struct.unpack_from('<I',X,fo(p))[0]
                                if not 0x401000<=v<0x10cc000: break
                                t.append(v);p+=4
                            if t: s.tabs[a]=sorted(set(t)); s.calls.update(t)
                        break
    # ---- 블록과 부동소수 스택 깊이
    def lib(s,i): return i.mnemonic=='jmp' and i.operands[0].type==X86_OP_IMM and (i.operands[0].imm&0xffffffff) in INTR
    def tail(s,i): return i.mnemonic=='jmp' and i.operands[0].type!=X86_OP_IMM and i.address not in s.jt
    def succ(s,i):
        m=i.mnemonic;n=i.address+i.size
        if m.startswith('ret') or m=='int3' or s.tail(i) or s.lib(i): return []
        if m=='jmp': return s.jt.get(i.address) or [i.operands[0].imm&0xffffffff]
        if m[0]=='j': return [n,i.operands[0].imm&0xffffffff]
        return [n]
    err=None; busy=False; asked=False
    def fpu(s):
        if s.err: raise Bad(s.err)
        if s.busy: s.asked=True; return
        if s.net is not None: return
        s.busy=True
        try:
            try: s.fpu2()
            except Bad as e: s.solve(e)
        except Bad as e: s.err=str(e); raise
        except (IndexError,KeyError,TypeError,struct.error) as e: s.err='틀 '+repr(e)[:60]; raise Bad(s.err)
        finally: s.busy=False
        if s.asked and (s.net or s.need): s.err='되부름 부동'; raise Bad(s.err)
    def solve(s,e):
        # 간접 부름이 부동 값을 돌려주는지 모를 때: 전체가 앞뒤가 맞는 조합이 하나뿐이면 그것으로 정한다
        import itertools
        C=[a+s.S[a].size for a in s.order if s.S[a].mnemonic=='call' and (s.S[a].operands[0].type!=X86_OP_IMM and a not in s.tabs or s.S[a].operands[0].type==X86_OP_IMM and (s.S[a].operands[0].imm&0xffffffff) in s.P.unk)]
        C=[c for c in C if c not in HINT]
        if not C or len(C)>14: raise e
        base={c:s.fx(s.S[max(a for a in s.order if a<c)],0)[0] for c in C}
        for n in (1,2):
            ok=[]
            for q in itertools.combinations(C,n):
                s.trial={c:1-base[c] if base[c] in(0,1) else 1 for c in q}
                try: s.net=None;s.need=0; s.fpu2()
                except Bad: continue
                if s.need==0: ok.append(dict(s.trial))
            if ok:
                s.trial=ok[0]; s.P.solved[s.g]=(len(ok),ok[0]); s.net=None;s.need=0
                if len(ok)>1 and n==1 and len({tuple(o.values()) for o in ok})>1: break
                s.fpu2(); return
        s.trial={}; raise e
    trial={}
    def fpu2(s):
        s.net=0; D={s.g:0};todo=[s.g];low=0;nets=set();tails=set();s.ret1=set()
        while todo:
            a=todo.pop()
            while True:
                i=s.S[a];d=D[a];m=i.mnemonic;d2,l=s.fx(i,d);low=min(low,l)
                q=s.succ(i)
                if not q:
                    if m.startswith('ret'): nets.add(d2)
                    elif s.lib(i): n,k=CRTEFF[i.operands[0].imm&0xffffffff]; nets.add(d2+n); low=min(low,d2-k)
                    elif s.tail(i): tails.add(d2+HINT.get(i.address+i.size,0))
                    break
                for t in q[1:]:
                    if t not in D: D[t]=d2;todo.append(t)
                    elif D[t]!=d2 and s.S[t].mnemonic!='int3': raise Bad('부동 깊이 %x %d %d'%(t,D[t],d2))
                a=q[0]
                if a in D:
                    if D[a]!=d2 and s.S[a].mnemonic!='int3': raise Bad('부동 깊이 %x %d %d'%(a,D[a],d2))
                    break
                D[a]=d2
        nets=nets or tails
        if len(nets)>1: raise Bad('부동 끝 깊이 %s'%nets)
        s.D=D;s.net=nets.pop() if nets else 0;s.need=-low
        if s.need>0 and (s.icall or any(t in s.P.unk for t in s.calls)): raise Bad('부동 깊이 의심')
        if s.need>4 or s.net+s.need>4: raise Bad('부동 깊이 범위 %d %d'%(s.need,s.net))
    def fx(s,i,d):
        m=i.mnemonic
        if m=='call':
            o=i.operands[0]
            if o.type==X86_OP_IMM:
                t=o.imm&0xffffffff
                if t in NOPCALL or t in CHKSTK: return d,d
                n,k=s.P.fpueff(t)
                if n is not None: return d+n,d-k
            # 간접 부름: 표가 있으면 표 속 함수들로 정하고, 없으면 바로 뒤에서 부동 값을 꺼내 쓰는지로 짐작
            a=i.address+i.size
            if a in HINT: return d+HINT[a],d
            if a in s.trial: return d+s.trial[a],d
            if i.address in s.tabs:
                e={s.P.fpueff(t) for t in s.tabs[i.address]}
                if len(e)!=1 or None in [x[0] for x in e]: raise Bad('표 속 부동 다름')
                n,k=e.pop()
                if k: raise Bad('표 속 부동 인자')
                return d+n,d
            for _ in range(6):
                j=s.S.get(a)
                if not j or j.mnemonic[0]=='j' or j.mnemonic=='call' or j.mnemonic.startswith('ret'): break
                if j.mnemonic in('fld','fild','fld1','fldz'): break
                if j.mnemonic[0]=='f' and j.mnemonic not in('fnstsw','fnstcw','fldcw'): return (d+1,d) if d==0 else (d,d)
                a+=j.size
            return d,d
        if m[0]!='f': return d,d
        if m in('fld','fild','fld1','fldz','fldpi','fldl2e','fldln2'): 
            if i.operands and i.operands[0].type==X86_OP_REG: return d+1,d-1-s.sti(i,0)
            return d+1,d
        if m in('fnstsw','fnstcw','fldcw','fnclex','finit','fninit'): return d,d
        k=max([s.sti(i,n) for n,o in enumerate(i.operands) if o.type==X86_OP_REG] or [0])
        pop=1 if m in('fstp','fistp','fisttp','fcomp','fucomp','faddp','fmulp','fsubp','fsubrp','fdivp','fdivrp','fcompi','fucompi','fyl2x','fpatan') else 2 if m in('fcompp','fucompp') else 0
        if m in('faddp','fmulp','fsubp','fsubrp','fdivp','fdivrp','fcompp','fucompp','fxch','fcom','fucom','fcomp','fucomp') and not any(o.type==X86_OP_MEM for o in i.operands): k=max(k,1)
        return d-pop,d-1-k
    def sti(s,i,n):
        r=i.reg_name(i.operands[n].reg); return int(r[3]) if r.startswith('st(') else 0
    # ---- 값
    def addr(s,o,i):
        M=o.mem;t=[]
        if M.base: t.append(i.reg_name(M.base))
        if M.index: t.append('%s*%d'%(i.reg_name(M.index),M.scale) if M.scale>1 else i.reg_name(M.index))
        dd=M.disp&0xffffffff
        if dd or not t: t.append('0x%xu'%dd)
        e='+'.join(t)
        if M.segment:
            sg=i.reg_name(M.segment)
            if sg=='fs': e='c->fs+'+e
        return 'A(%s)'%e
    def rd(s,o,i,z=None):
        z=z or o.size
        if o.type==X86_OP_REG:
            r=i.reg_name(o.reg)
            if r in R32: return r
            if r in R16: return '(%s&0xffffu)'%R16[r]
            if r in R8L: return '(%s&0xffu)'%R8L[r]
            if r in R8H: return '((%s>>8)&0xffu)'%R8H[r]
            raise Bad('레지스터 '+r)
        if o.type==X86_OP_IMM: return '0x%xu'%(o.imm&((1<<(8*z))-1))
        return 'L%d(%s)'%(8*z,s.addr(o,i))
    def wr(s,o,i,v):
        if o.type==X86_OP_REG:
            r=i.reg_name(o.reg)
            if r in R32: return '%s=%s;'%(r,v)
            if r in R16: r=R16[r]; return '%s=(%s&0xffff0000u)|((%s)&0xffffu);'%(r,r,v)
            if r in R8L: r=R8L[r]; return '%s=(%s&0xffffff00u)|((%s)&0xffu);'%(r,r,v)
            if r in R8H: r=R8H[r]; return '%s=(%s&0xffff00ffu)|(((%s)&0xffu)<<8);'%(r,r,v)
            raise Bad('레지스터 '+r)
        return 'S%d(%s,%s);'%(8*o.size,s.addr(o,i),v)
    def x(s,o,i): return i.reg_name(o.reg)
    def xlo64(s,o,i): return s.x(o,i)+'_l' if o.type==X86_OP_REG else 'L64(%s)'%s.addr(o,i)
    def xlo32(s,o,i): return '(u32)%s_l'%s.x(o,i) if o.type==X86_OP_REG else 'L32(%s)'%s.addr(o,i)
    def xhi64(s,o,i): return s.x(o,i)+'_h' if o.type==X86_OP_REG else 'L64(%s+8)'%s.addr(o,i)
    def st(s,d,k=0):
        n=d-1-k; return 'r%d'%n if n>=0 else 'q%d'%(-n)
    CC={'e':'ZF','ne':'!ZF','b':'CF','ae':'!CF','be':'(CF|ZF)','a':'!(CF|ZF)','l':'LT','ge':'!LT','le':'(LT|ZF)','g':'!(LT|ZF)','s':'SF','ns':'!SF','p':'PF','np':'!PF','o':'OF','no':'!OF'}
    def flg(s,kind,z,a='_a',b='_b',r='_r'):
        sh=8*z-1;t='(i%d)'%(8*z); u='(u%d)'%(8*z)
        base='ZF=%s%s==0;SF=(%s>>%d)&1;PF=PAR(%s);'%(u,r,r,sh,r)
        if kind=='sub': return base+'CF=%s%s<%s%s;OF=(((%s^%s)&(%s^%s))>>%d)&1;LT=%s%s<%s%s;'%(u,a,u,b,a,b,a,r,sh,t,a,t,b)
        if kind=='add': return base+'CF=%s%s<%s%s;OF=(((%s^%s)&(%s^%s))>>%d)&1;LT=SF^OF;'%(u,r,u,a,a,r,b,r,sh)
        if kind=='log': return base+'CF=0;OF=0;LT=SF;'
        if kind=='inc': return base+'OF=%s==%s;LT=SF^OF;'%(u+r,'%s(1u<<%d)'%(u,sh))
        if kind=='dec': return base+'OF=%s==%s;LT=SF^OF;'%(u+r,'%s((1u<<%d)-1)'%(u,sh))
    def ins(s,i):
        m=i.mnemonic;O=i.operands;d=s.D[i.address];rd=lambda n,z=None:s.rd(O[n],i,z);wr=lambda n,v:s.wr(O[n],i,v)
        if i.prefix[0]==0xf0: raise Bad('자물쇠')
        if m in('nop','wait'): return ''
        if m=='int3': return '__builtin_trap();'
        if m=='xchg':
            if any(o.type==X86_OP_MEM for o in O): raise Bad('자물쇠')
            return '{u32 _x=%s,_y=%s;%s%s}'%(rd(0),rd(1),wr(0,'_y'),wr(1,'_x'))
        if m=='mov': return wr(0,rd(1,O[0].size))
        if m=='movzx': return wr(0,rd(1))
        if m=='movsx': return wr(0,'(u32)(i32)(i%d)%s'%(8*O[1].size,rd(1)))
        if m=='lea': return wr(0,'(u32)'+s.addr(O[1],i)[1:].join(['','']))
        if m=='push':
            z=O[0].size
            if z!=4 and O[0].type!=X86_OP_IMM: raise Bad('push %d'%z)
            return '{u32 _v=%s;esp-=4;S32(A(esp),_v);}'%rd(0,4)
        if m=='pop': return '{u32 _v=L32(A(esp));esp+=4;%s}'%wr(0,'_v')
        if m=='leave': return 'esp=ebp;ebp=L32(A(esp));esp+=4;'
        if m in('add','sub','cmp'):
            z=O[0].size;op='+' if m=='add' else '-'
            return '{u32 _a=%s,_b=%s,_r=_a%s_b;%s%s}'%(rd(0),rd(1,z),op,s.flg('add' if m=='add' else 'sub',z),'' if m=='cmp' else wr(0,'_r'))
        if m in('and','or','xor','test'):
            z=O[0].size
            if m=='xor' and O[1].type==X86_OP_REG and O[0].reg==O[1].reg: return wr(0,'0u')+'{u32 _r=0;%s}'%s.flg('log',z)
            return '{u32 _r=%s%s%s;%s%s}'%(rd(0),{'and':'&','or':'|','xor':'^','test':'&'}[m],rd(1,z),s.flg('log',z),'' if m=='test' else wr(0,'_r'))
        if m in('inc','dec'): return '{u32 _r=%s%s1u;%s%s}'%(rd(0),'+' if m=='inc' else '-',s.flg(m,O[0].size),wr(0,'_r'))
        if m=='not': return wr(0,'~%s'%rd(0))
        if m=='neg': return '{u32 _a=0,_b=%s,_r=0u-_b;%s%s}'%(rd(0),s.flg('sub',O[0].size),wr(0,'_r'))
        if m in('adc','sbb') and O[0].size!=4:
            z=8*O[0].size; ad=m=='adc'
            return '{u32 _a=%s,_b=%s,_w=_a%s_b%sCF,_r=_w&%du;CF=(_w>>%d)&1;ZF=_r==0;SF=_r>>%d;PF=PAR(_r);OF=((%s(_a^_b)&(_a^_r))>>%d)&1;LT=SF^OF;%s}'%(rd(0),rd(1,O[0].size),*('++' if ad else '--'),(1<<z)-1,z,z-1,'~' if ad else '',z-1,wr(0,'_r'))
        if m=='sbb': return '{u32 _a=%s,_b=%s,_c=CF,_r=_a-_b-_c;CF=((u64)_a)<((u64)_b+_c);ZF=_r==0;SF=_r>>31;PF=PAR(_r);OF=(((_a^_b)&(_a^_r))>>31)&1;LT=SF^OF;%s}'%(rd(0),rd(1,O[0].size),wr(0,'_r'))
        if m in('shl','sal','shr','sar'):
            if O[0].size!=4:
                z=8*O[0].size;n=rd(1,1) if len(O)>1 else '1u'
                e={'shl':'(_a<<_n)&_m','sal':'(_a<<_n)&_m','shr':'_a>>_n','sar':'((u32)((i32)(i%d)_a>>_n))&_m'%z}[m]; cf='(_a>>(%d-_n))&1'%z if m in('shl','sal') else '(_a>>(_n-1))&1'
                return '{u32 _m=(1u<<%d)-1,_a=%s,_n=(%s)&31;if(_n>=%d)__builtin_trap();if(_n){u32 _r=%s;CF=%s;ZF=_r==0;SF=_r>>%d;PF=PAR(_r);OF=0;LT=SF;%s}}'%(z,rd(0),n,z,e,cf,z-1,wr(0,'_r'))
            n=rd(1,1) if len(O)>1 else '1u'
            e={'shl':'_a<<_n','sal':'_a<<_n','shr':'_a>>_n','sar':'(u32)((i32)_a>>_n)'}[m]; cf='(_a>>(32-_n))&1' if m in('shl','sal') else '(_a>>(_n-1))&1'
            return '{u32 _a=%s,_n=(%s)&31;if(_n){u32 _r=%s;CF=%s;ZF=_r==0;SF=_r>>31;PF=PAR(_r);OF=0;LT=SF;%s}}'%(rd(0),n,e,cf,wr(0,'_r'))
        if m=='imul':
            if len(O)==1: return '{i64 _p=(i64)(i32)eax*(i32)%s;eax=(u32)_p;edx=(u32)(_p>>32);}'%rd(0)
            a,b=(rd(1),rd(2,4)) if len(O)==3 else (rd(0),rd(1)); return wr(0,'(%s)*(%s)'%(a,b))
        if m=='mul' and O[0].size==4: return '{u64 _p=(u64)eax*%s;eax=(u32)_p;edx=(u32)(_p>>32);}'%rd(0)
        if m=='idiv' and O[0].size==4: return '{i64 _n=(i64)(((u64)edx<<32)|eax);i32 _d=(i32)%s;eax=(u32)(_n/_d);edx=(u32)(_n%%_d);}'%rd(0)
        if m=='div' and O[0].size==4: return '{u64 _n=((u64)edx<<32)|eax;u32 _d=%s;eax=(u32)(_n/_d);edx=(u32)(_n%%_d);}'%rd(0)
        if m=='cdq': return 'edx=(u32)((i32)eax>>31);'
        if m=='rdtsc': return '{u64 _t=TSC();eax=(u32)_t;edx=(u32)(_t>>32);}'
        if m=='cbw': return 'eax=(eax&0xffff0000u)|((u32)(i32)(i8)eax&0xffffu);'
        if m in('rol','ror') and O[0].size==4:
            n=rd(1,1) if len(O)>1 else '1u'; return '{u32 _a=%s,_n=(%s)&31;if(_n){u32 _r=%s;CF=%s;%s}}'%(rd(0),n,'(_a<<_n)|(_a>>(32-_n))' if m=='rol' else '(_a>>_n)|(_a<<(32-_n))','_r&1' if m=='rol' else '_r>>31',wr(0,'_r'))
        if m in('shld','shrd') and O[0].size==4:
            return '{u32 _a=%s,_b=%s,_n=(%s)&31;if(_n){u32 _r=%s;CF=%s;ZF=_r==0;SF=_r>>31;PF=PAR(_r);OF=0;LT=SF;%s}}'%(rd(0),rd(1),rd(2,1),'(_a<<_n)|(_b>>(32-_n))' if m=='shld' else '(_a>>_n)|(_b<<(32-_n))','(_a>>(32-_n))&1' if m=='shld' else '(_a>>(_n-1))&1',wr(0,'_r'))
        if m=='adc' and O[0].size==4: return '{u32 _a=%s,_b=%s,_c=CF,_r=_a+_b+_c;CF=((u64)_a+_b+_c)>>32;ZF=_r==0;SF=_r>>31;PF=PAR(_r);OF=((~(_a^_b)&(_a^_r))>>31)&1;LT=SF^OF;%s}'%(rd(0),rd(1,4),wr(0,'_r'))
        if m in('rcr','rcl') and O[0].size==4:
            if len(O)>1 and (O[1].type!=X86_OP_IMM or O[1].imm!=1): raise Bad('명령 '+m)
            return '{u32 _a=%s,_c=CF,_r=%s;CF=%s;OF=%s;LT=SF^OF;%s}'%(rd(0),*(('(_a>>1)|(_c<<31)','_a&1','((_r>>31)^(_r>>30))&1') if m=='rcr' else ('(_a<<1)|_c','_a>>31','((_r>>31)^(_a>>31))&1')),wr(0,'_r'))
        if m=='cwde': return 'eax=(u32)(i32)(i16)eax;'
        if m.startswith('set'): return wr(0,'(u32)(%s)'%s.CC[m[3:]])
        if m.startswith('cmov'): return 'if(%s){%s}'%(s.CC[m[4:]],wr(0,rd(1)))
        if m=='lahf': return 'eax=(eax&0xffff00ffu)|((SF<<7|ZF<<6|PF<<2|2u|CF)<<8);'
        if m=='rep stosd':
            return 'STOSD(edi,eax,ecx);edi+=ecx*4;ecx=0;' if not s.ccfill(i) else 'CCFILL(edi,ecx);edi+=ecx*4;ecx=0;' # 빼면 안 된다: 안 채운 칸을 읽는 행렬 함수가 있어 찌꺼기 nan 이 퍼진다
        if m=='rep movsd': return 'MOVSD(edi,esi,ecx);edi+=ecx*4;esi+=ecx*4;ecx=0;'
        if m=='rep movsb': return 'MOVSB(edi,esi,ecx);edi+=ecx;esi+=ecx;ecx=0;'
        if m=='call': return s.call(i,d)
        if m.startswith('ret'):
            n=O[0].imm if O else 0
            return 'esp+=%du;goto out;'%(4+n)
        if s.lib(i): return 'esp+=4;'+INTR[i.operands[0].imm&0xffffffff](s,d)+'goto out;'
        if s.tail(i):
            n=HINT.get(i.address+i.size,0); return '{u32 _t=%s;C T;@Pall@EXTI(&T,m,_t,%d,0x%xu);@Gall@%s}goto out;'%(rd(0),n,i.address,'%s=T.f[0];'%s.st(d+1) if n else '')
        if m[0]=='j':
            if i.address in s.jt:
                idx=i.reg_name(O[0].mem.index); return 'switch(%s){%sdefault:__builtin_trap();}'%(idx,''.join('case %d:goto L%x;'%(n,t) for n,t in enumerate(s.jt[i.address])))
            t='goto L%x;'%(O[0].imm&0xffffffff)
            return t if m=='jmp' else 'if(%s)%s'%(s.CC[{'jz':'je','jnz':'jne','jnb':'jae','jnae':'jb'}.get(m,m)[1:]],t)
        if m[0]=='f': return s.fp(i,d)
        return s.sse(i)
    def ccfill(s,i):
        # 앞 몇 명령 안에서 eax 에 0xcccccccc 를 넣었는가
        k=s.order.index(i.address)
        for a in reversed(s.order[max(0,k-4):k]):
            j=s.S[a]
            if j.mnemonic=='mov' and j.operands[0].type==X86_OP_REG and j.reg_name(j.operands[0].reg)=='eax': return j.operands[1].type==X86_OP_IMM and j.operands[1].imm&0xffffffff==0xcccccccc
        return False
    def call(s,i,d):
        o=i.operands[0]
        if o.type==X86_OP_IMM:
            t=o.imm&0xffffffff
            if t in NOPCALL: return ''
            if t in CHKSTK: return 'esp-=eax;'
            if t in INTR: return 'S32(A(esp-4),0x%xu);'%(i.address+i.size)+INTR[t](s,d) # 돌아올 주소도 원래처럼 스택에 남긴다(안 채운 칸으로 읽는 함수가 있다)
            n,k=s.P.fpueff(t)
            if n is None: n=s.fx(i,d)[0]-d;k=0; s.P.guess.setdefault(t,set()).add(s.g)
            w='%x'%t if t in s.P.F else 'all'
            f='FN(%x)(&T,m);'%t if t in s.P.F else 'EXT(&T,m,E_%x,%d,%d,0x%xu);'%(t,n,k,i.address)
            if t not in s.P.F: s.P.ext.add(t)
            f='S32(A(esp),0x%xu);'%(i.address+i.size)+f # 옮긴 함수끼리도 돌아올 주소를 쓴다(f29770: w 칸이 이 값을 읽는다)
        else:
            n,l=s.fx(i,d); n-=d; k=0; w='all'; f='S32(A(esp),0x%xu);'%(i.address+i.size)+''.join('if(_t==0x%xu)FN(%x)(&T,m);else '%(t,t) for t in s.tabs.get(i.address,[]) if t in s.P.F and s.P.fpueff(t)==(n,0))+'EXTI(&T,m,_t,%d,0x%xu);'%(n,i.address)
        pre='{%sesp-=4;C T;@P%s@'%('' if o.type==X86_OP_IMM else 'u32 _t=%s;'%s.rd(o,i),w)
        for j in range(k): pre+='T.f[%d]=%s;'%(j,s.st(d,j))
        post='@G%s@'%w
        for j in range(n+k): post+='%s=T.f[%d];'%(s.st(d+n,j),j)
        return pre+f+post+'}'
    def fp(s,i,d):
        m=i.mnemonic;O=i.operands;mem=O and O[0].type==X86_OP_MEM; T=s.st(d)
        def src():
            o=O[0]; a=s.addr(o,i)
            return 'LF(%s)'%a if o.size==4 else 'LD(%s)'%a if o.size==8 else (_ for _ in ()).throw(Bad('80비트'))
        if m=='fld': return '%s=%s;'%(s.st(d+1),src() if mem else s.st(d,s.sti(i,0)))
        if m=='fild': o=O[0]; return '%s=(double)(i%d)L%d(%s);'%(s.st(d+1),8*o.size,8*o.size,s.addr(o,i))
        if m in('fld1','fldz','fldpi'): return '%s=%s;'%(s.st(d+1),{'fld1':'1.0','fldz':'0.0','fldpi':'3.14159265358979323846'}[m])
        if m in('fst','fstp'):
            if mem:
                o=O[0]
                if o.size==4: return 'SF32(%s,%s);'%(s.addr(o,i),T)
                if o.size==8: return 'SD(%s,%s);'%(s.addr(o,i),T)
                raise Bad('80비트')
            return '%s=%s;'%(s.st(d,s.sti(i,0)),T)
        if m in('fistp','fist'): o=O[0]; return 'S%d(%s,(u%d)FI%d(%s,cw));'%(8*o.size,s.addr(o,i),8*o.size,8*o.size,T)
        if m=='fnstcw': return 'S16(%s,cw);'%s.addr(O[0],i)
        if m=='fldcw': return 'cw=L16(%s);'%s.addr(O[0],i)
        if m=='fnstsw': return s.wr(O[0],i,'sw')
        if m=='fchs': return '%s=-%s;'%(T,T)
        if m=='fabs': return '%s=__builtin_fabs(%s);'%(T,T)
        if m=='fsqrt': return '%s=__builtin_sqrt(%s);'%(T,T)
        if m in('fiadd','fimul','fisub','fisubr','fidiv','fidivr'):
            o=O[0]; v='(double)(i%d)L%d(%s)'%(8*o.size,8*o.size,s.addr(o,i)); op={'a':'+','m':'*','s':'-','d':'/'}[m[2]]
            return '%s=%s%s%s;'%((T,v,op,T) if m[-1]=='r' else (T,T,op,v))
        if m=='fxch': k=s.sti(i,len(O)-1) if O else 1; k=k or 1; return '{double _t=%s;%s=%s;%s=_t;}'%(T,T,s.st(d,k),s.st(d,k))
        b={'fadd':'+','fmul':'*','fsub':'-','fdiv':'/'}
        base=m.rstrip('p') if m not in('fsubrp','fdivrp') else m[:-1]
        if base in('fadd','fmul','fsub','fdiv','fsubr','fdivr'):
            rv=base.endswith('r') and base!='fdiv'; op=b[base[:4]]
            if m[-1]=='p': k=s.sti(i,0) if O else 1; k=k or 1; D=s.st(d,k);a,c=D,T
            elif mem: D=T;a,c=T,src()
            else:
                if len(O)==2: D=s.st(d,s.sti(i,0));a,c=D,s.st(d,s.sti(i,1))
                else:
                    # capstone 은 st(0) 을 생략하기도 한다. 부호 첫 바이트로 방향을 가린다
                    k=s.sti(i,0); D,c=(T,s.st(d,k)) if i.bytes[0]==0xd8 else (s.st(d,k),T); a=D
            if rv: a,c=c,a
            return '%s=%s%s%s;'%(D,a,op,c)
        if m in('fcom','fcomp','fcompp','fucom','fucomp','fucompp'):
            c=src() if mem else s.st(d,(s.sti(i,len(O)-1) if O else 1) or 1); return 'sw=FC(%s,%s);'%(T,c)
        if m in('fcomi','fcompi','fucomi','fucompi'): c=s.st(d,s.sti(i,len(O)-1)); return 'FLG(%s,%s);'%(T,c)
        raise Bad('부동 '+m)
    def sse(s,i):
        m=i.mnemonic;O=i.operands;X0=lambda:s.x(O[0],i); mem0=O[0].type==X86_OP_MEM
        if m=='movss':
            if mem0: return 'S32(%s,(u32)%s_l);'%(s.addr(O[0],i),s.x(O[1],i))
            if O[1].type==X86_OP_MEM: return '%s_l=L32(%s);%s_h=0;'%(X0(),s.addr(O[1],i),X0())
            return '%s_l=(%s_l&0xffffffff00000000ull)|(u32)%s_l;'%(X0(),X0(),s.x(O[1],i))
        if m=='movsd':
            if mem0: return 'S64(%s,%s_l);'%(s.addr(O[0],i),s.x(O[1],i))
            if O[1].type==X86_OP_MEM: return '%s_l=L64(%s);%s_h=0;'%(X0(),s.addr(O[1],i),X0())
            return '%s_l=%s_l;'%(X0(),s.x(O[1],i))
        if m=='movq':
            if mem0: return 'S64(%s,%s_l);'%(s.addr(O[0],i),s.x(O[1],i))
            return '%s_l=%s;%s_h=0;'%(X0(),s.xlo64(O[1],i),X0())
        if m=='movd':
            if O[0].type==X86_OP_REG and i.reg_name(O[0].reg).startswith('xmm'): return '%s_l=%s;%s_h=0;'%(X0(),s.rd(O[1],i),X0())
            return s.wr(O[0],i,'(u32)%s_l'%s.x(O[1],i))
        if m in('movaps','movapd','movdqa','movups','movupd','movdqu'):
            if mem0: a=s.addr(O[0],i); return '{u32 _p=%s;S64(_p,%s_l);S64(_p+8,%s_h);}'%(a,s.x(O[1],i),s.x(O[1],i))
            return '{u64 _l=%s,_h=%s;%s_l=_l;%s_h=_h;}'%(s.xlo64(O[1],i),s.xhi64(O[1],i),X0(),X0())
        A={'add':'+','sub':'-','mul':'*','div':'/'}
        if m[:3] in A and m[3:]=='sd': return '%s_l=DB(BD(%s_l)%sBD(%s));'%(X0(),X0(),A[m[:3]],s.xlo64(O[1],i))
        if m[:3] in A and m[3:]=='ss': return '%s_l=(%s_l&0xffffffff00000000ull)|FB(BF((u32)%s_l)%sBF(%s));'%(X0(),X0(),X0(),A[m[:3]],s.xlo32(O[1],i))
        if m[:3] in A and m[3:]=='ps':
            return '{u64 _l=%s,_h=%s;%s_l=PS(%s_l,_l,%s);%s_h=PS(%s_h,_h,%s);}'%(s.xlo64(O[1],i),s.xhi64(O[1],i),X0(),X0(),A[m[:3]],X0(),X0(),A[m[:3]])
        if m=='sqrtsd': return '%s_l=DB(__builtin_sqrt(BD(%s)));'%(X0(),s.xlo64(O[1],i))
        if m=='sqrtss': return '%s_l=(%s_l&0xffffffff00000000ull)|FB(__builtin_sqrtf(BF(%s)));'%(X0(),X0(),s.xlo32(O[1],i))
        if m=='cvtps2pd': return '{u64 _s=%s;%s_l=DB((double)BF((u32)_s));%s_h=DB((double)BF((u32)(_s>>32)));}'%(s.xlo64(O[1],i),X0(),X0())
        if m=='cvtpd2ps': return '{u64 _l=%s,_h=%s;%s_l=FB((float)BD(_l))|((u64)FB((float)BD(_h))<<32);%s_h=0;}'%(s.xlo64(O[1],i),s.xhi64(O[1],i),X0(),X0())
        if m=='cvtss2sd': return '%s_l=DB((double)BF(%s));'%(X0(),s.xlo32(O[1],i))
        if m=='cvtsd2ss': return '%s_l=(%s_l&0xffffffff00000000ull)|FB((float)BD(%s));'%(X0(),X0(),s.xlo64(O[1],i))
        if m=='cvtsi2ss': return '%s_l=(%s_l&0xffffffff00000000ull)|FB((float)(i32)%s);'%(X0(),X0(),s.rd(O[1],i))
        if m=='cvtsi2sd': return '%s_l=DB((double)(i32)%s);'%(X0(),s.rd(O[1],i))
        if m=='cvttss2si': return s.wr(O[0],i,'TI((double)BF(%s))'%s.xlo32(O[1],i))
        if m=='cvttsd2si': return s.wr(O[0],i,'TI(BD(%s))'%s.xlo64(O[1],i))
        if m in('comiss','ucomiss'): return 'FLG((double)BF(%s),(double)BF(%s));'%(s.xlo32(O[0],i),s.xlo32(O[1],i))
        if m in('comisd','ucomisd'): return 'FLG(BD(%s),BD(%s));'%(s.xlo64(O[0],i),s.xlo64(O[1],i))
        L={'xorps':'^','xorpd':'^','pxor':'^','andps':'&','andpd':'&','pand':'&','orps':'|','orpd':'|','por':'|'}
        if m in L:
            if m in('xorps','xorpd','pxor') and O[1].type==X86_OP_REG and O[0].reg==O[1].reg: return '%s_l=0;%s_h=0;'%(X0(),X0())
            return '{u64 _l=%s,_h=%s;%s_l%s=_l;%s_h%s=_h;}'%(s.xlo64(O[1],i),s.xhi64(O[1],i),X0(),L[m],X0(),L[m])
        if m in('andnps','andnpd'): return '{u64 _l=%s,_h=%s;%s_l=~%s_l&_l;%s_h=~%s_h&_h;}'%(s.xlo64(O[1],i),s.xhi64(O[1],i),X0(),X0(),X0(),X0())
        raise Bad('명령 %s %s'%(m,i.op_str))
    def emit(s):
        s.fpu(); tg=set()
        for a in s.order:
            i=s.S[a]
            if i.mnemonic[0]=='j' and not s.tail(i) and not s.lib(i): tg.update(s.jt.get(a) or [i.operands[0].imm&0xffffffff])
        B=[];prev=None
        for a in s.order:
            i=s.S[a]
            if a in s.D:
                if prev is not None and prev!=a: B.append('goto L%x;'%prev); tg.add(prev)
                B.append(('L',a)); B.append(s.ins(i))
                q=s.succ(i); prev=q[0] if q and i.mnemonic!='jmp' else None
            else: continue
        if prev is not None: B.append('goto L%x;'%prev); tg.add(prev)
        txt=[]
        if s.order[0]!=s.g: txt.append('goto L%x;'%s.g); tg.add(s.g)
        for b in B:
            if isinstance(b,tuple):
                if b[1] in tg: txt.append('L%x:;'%b[1])
            elif b: txt.append(b)
        ds=max(s.D.values())+2
        h='static %s void FN(%x)(C*restrict c,u8*m){@R%x@double %s;u32 cw=c->cw,sw=0;'%(s.P.attr(s),s.g,s.g,','.join(['r%d=0'%k for k in range(ds)]+['q%d=c->f[%d]'%(k+1,k) for k in range(4)]))
        # 끝날 때 맨 위 값들을 넘긴다
        e='out:@S%x@'%s.g+''.join('c->f[%d]=%s;'%(j,s.st(s.net,j)) for j in range(max(0,s.net+s.need)))+'}'
        return h+'\n'+'\n'.join(txt)+'\n'+e
class Lib(Fn):
    # 몸통이 INTR 한 줄인 함수
    def __init__(s,g,P):
        s.g=g;s.P=P;s.S={};s.jt={};s.order=[];s.calls=set();s.ext=set();s.icall=False;s.tabs={};s.D={g:0};s.net,s.need=CRTEFF[g]
    def fpu(s): s.D={s.g:0};s.net,s.need=CRTEFF[s.g]
    def emit(s):
        s.fpu(); e='out:@S%x@'%s.g+''.join('c->f[%d]=%s;'%(j,s.st(s.net,j)) for j in range(max(0,s.net+s.need)))+'}'
        return 'static NOINL void FN(%x)(C*restrict c,u8*m){@R%x@double r0=0,r1=0,%s;u32 cw=c->cw,sw=0;\nesp+=4;%s\n'%(s.g,s.g,','.join('q%d=c->f[%d]'%(k+1,k) for k in range(4)),INTR[s.g](s,0))+e
class Prog:
    def __init__(s,roots,stop):
        s.F={};s.ext=set();s.bad={};s.solved={};s.guess={};s.unkwhy={};s.unk=set();s.busy=set();s.stop=stop;s.eff={};todo=list(roots);s.roots=roots
        while todo:
            g=todo.pop()
            if g in s.F or g in s.bad or stop(g) or g in KEEP86: continue
            try: s.F[g]=(Lib if g in INTR else Fn)(g,s); todo+=list(s.F[g].calls)
            except Bad as e: s.bad[g]=str(e)
    def fpueff(s,t):
        if t in s.F:
            f=s.F[t]
            try: f.fpu()
            except Bad: return (None,0)
            return f.net,f.need
        if t in CRTEFF: return CRTEFF[t]
        if t not in s.eff:
            s.eff[t]=(None,0)
            if len(s.busy)>6: del s.eff[t]; return (None,0)
            s.busy.add(t)
            try: f=Fn(t,s); f.fpu(); s.eff[t]=(f.net,f.need)
            except (Bad,RecursionError,struct.error,TypeError,KeyError,IndexError) as e: s.eff[t]=(None,0); s.unk.add(t); s.unkwhy[t]=str(e)[:40]
            finally: s.busy.discard(t)
        return s.eff[t]
    def attr(s,f):
        if not hasattr(s,'uses'):
            s.uses=collections.Counter(); s.tabt=set()
            for h in s.F.values():
                s.tabt.update(t for v in h.tabs.values() for t in v)
                for i in h.S.values():
                    if i.mnemonic=='call' and i.operands[0].type==X86_OP_IMM: s.uses[i.operands[0].imm&0xffffffff]+=1
        n=len(f.order)
        if isinstance(f,Lib) or f.g in s.tabt or f.tabs: return 'NOINL'
        return 'INL' if n<=70 or n<=170 and s.uses[f.g]<=6 or s.uses[f.g]==1 and n<=400 else 'NOINL'
    def write(s,path):
        out={}
        while True:
            ch=False; out={}; s.ext=set()
            for g,f in list(s.F.items()):
                try: out[g]=f.emit()
                except (Bad,IndexError,KeyError,TypeError,struct.error) as e: s.bad[g]=str(e) if isinstance(e,Bad) else '틀 '+repr(e)[:60]; del s.F[g]; ch=True
            if not ch: break
            for f in s.F.values(): f.net=None;f.need=0;f.asked=False;f.err=None
            s.eff={}
        o=open(path,'w',encoding='utf8',newline='\n')
        for e in sorted(s.ext): o.write('#define E_%x %d\n'%(e,sorted(s.ext).index(e)))
        o.write('static const u32 g_extva[]={%s0};\n'%''.join('0x%xu,'%e for e in sorted(s.ext)))
        # 함수마다 쓰는 레지스터 (부르는 함수 것까지)
        G=R32; ALL=set(G)|{'xmm%d'%k for k in range(8)}|{'cw'}; U={}; K={}
        for g,t in out.items():
            u=set(re.findall(r'\b(e[a-d]x|e[sd]i|e[sb]p)\b',t))|set(re.findall(r'\b(xmm\d)_[lh]',t))|{'esp'}
            if '@Pall@' in t: u=set(ALL)
            if re.search(r'\bcw=(?!c->cw)',t): u.add('cw')
            U[g]=u; K[g]={int(x,16) for x in re.findall(r'@P([0-9a-f]+)@',t.replace('@Pall@',''))}
        ch=True
        while ch:
            ch=False
            for g in U:
                n=len(U[g])
                for k in K[g]: U[g]|=U[k]
                ch|=len(U[g])!=n
        xs=lambda u:sorted(x for x in u if x[0]=='x'); gs=lambda u:[r for r in G if r in u]
        def put(u): return ''.join('T.%s=%s;'%(r,r) for r in gs(u))+''.join('T.xl[%s]=%s_l;T.xh[%s]=%s_h;'%(x[3],x,x[3],x) for x in xs(u))+'T.fs=c->fs;T.rt=c->rt;T.cw=cw;'
        def get(u): return ''.join('%s=T.%s;'%(r,r) for r in gs(u))+''.join('%s_l=T.xl[%s];%s_h=T.xh[%s];'%(x,x[3],x,x[3]) for x in xs(u))+('cw=T.cw;' if 'cw' in u else '')
        def regs(u): return 'u32 ZF=0,SF=0,CF=0,OF=0,PF=0,LT=0,'+','.join('%s=c->%s'%(r,r) for r in gs(u))+';'+''.join('u64 %s_l=c->xl[%s],%s_h=c->xh[%s];'%(x,x[3],x,x[3]) for x in xs(u))
        def save(u): return ''.join('c->%s=%s;'%(r,r) for r in gs(u))+''.join('c->xl[%s]=%s_l;c->xh[%s]=%s_h;'%(x[3],x,x[3],x) for x in xs(u))+('c->cw=cw;' if 'cw' in u else '')
        us=lambda k:ALL if k=='all' else U[int(k,16)]
        for g in out:
            out[g]=re.sub(r'@([PGRS])(all|[0-9a-f]+)@',lambda q:{'P':put,'G':get,'R':regs,'S':save}[q[1]](us(q[2])),out[g])
        part={};w=[0]*NPART; R=[g for g in s.roots if g in s.F]; RS=set(R)
        inl={g for g in s.F if s.attr(s.F[g])=='INL'}
        for g in sorted(s.F,key=lambda g:-len(s.F[g].order)):
            if g not in inl or g in RS: k=w.index(min(w)); part[g]=k; w[k]+=len(s.F[g].order)+60
        for g in s.F: o.write('%s void FN(%x)(C*restrict c,u8*m);\n'%('static INL' if g in inl else 'HID',g))
        for g in sorted(s.F):
            if g in inl: o.write(out[g]+'\n')
            else: o.write('#if PART==%d\n%s\n#endif\n'%(part[g],out[g].replace('static NOINL','NOINL',1)))
        I=G
        for n,g in enumerate(R):
            u=U[g]; f=s.F[g]
            ld=''.join('c.%s=R->r[%d];'%(r,I.index(r)) for r in gs(u))+''.join('c.xl[%s]=R->x[%d];c.xh[%s]=R->x[%d];'%(x[3],2*int(x[3]),x[3],2*int(x[3])+1) for x in xs(u))
            sv=''.join('R->r[%d]=c.%s;'%(I.index(r),r) for r in gs(u))+''.join('R->x[%d]=c.xl[%s];R->x[%d]=c.xh[%s];'%(2*int(x[3]),x[3],2*int(x[3])+1,x[3]) for x in xs(u))+('R->cw=(u16)c.cw;' if 'cw' in u else '')
            o.write('#if PART==%d\nWRAP(%d,%x,%d,%d,%s,%s)\n#endif\n'%(part[g],n,g,f.net,f.need,ld,sv))
        o.write('#if PART==0\n')
        for g in R: o.write('ROOTDECL(%x)\n'%g)
        o.write('const Root ROOTTAB[]={\n%s{0,0,0,0,0}};\n#endif\n'%''.join('ROOT(%x,%d,%d)\n'%(g,s.F[g].net,s.F[g].need) for g in R))
        s.R=R; s.w=w
        o.close()
NPART=6
if __name__=='__main__':
    H=json.load(open(os.path.join(HERE,'samples.json')))
    words=lambda n:[int(l.split('#')[0],16) for l in open(os.path.join(HERE,n),encoding='utf8') if l.split('#')[0].strip()]
    NATIVE=set(words('native.txt')); roots=[g for g in words('functions.txt') if g not in NATIVE]; rs=set(roots); small={}
    if fo(roots[0]) is None: sys.exit('실행 파일의 배치가 다릅니다')
    def stop(g):
        if g in rs: return False
        if g in NATIVE or 0xab0000<=g<0xae0000: return True
        if g not in small:
            try: S,_=body(g); small[g]=len(S)<=(90 if H.get(hex(g),0)>=2 else 26)
            except Bad: small[g]=False
        return not small[g]
    P=Prog(roots,stop); P.write(sys.argv[2]); R=[g for g in roots if g in P.F]
    print('함수 %d개 가운데 %d개를 옮김. 끼워 넣은 작은 함수까지 %d개, 바깥으로 부르는 함수 %d개'%(len(roots),len(R),len(P.F),len(P.ext)))
    for g,e in P.bad.items():
        if g in rs: print('  못 옮김',hex(g),e)
