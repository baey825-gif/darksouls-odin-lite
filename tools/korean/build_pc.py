# SPDX-License-Identifier: GPL-3.0-only
#   python build_pc.py <PC판 게임 폴더(dvdbnd*.bdt, .bhd5 가 있는 곳)> <출력 폴더>
# 결과는 게임 자료이므로 배포하지 않는다. The output is game data: do not distribute it.
# PC판 데이터 안의 공식 한글(KOREAN)을 영어 자리(ENGLISH)에 덮는 낱개 파일로 꺼낸다. 원본은 읽기만 한다.
import sys, os; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from arc import *
if len(sys.argv)!=3: sys.exit('python build_pc.py <게임 폴더> <출력 폴더>')
P=Arc(sys.argv[1]); OUT=sys.argv[2]
C=['msg/%s/item.msgbnd.dcx','msg/%s/menu.msgbnd.dcx','menu/%s/menu_local.tpf.dcx']+['font/%s/'+f+x for f in ('DSFont24','TalkFont24') for x in ('.ccm.dcx','.tpf.dcx')]
for c in C:
    k,e=P.has('/'+c%'KOREAN'),P.has('/'+c%'ENGLISH'); print(c,'한글',k and (k[0],k[2]),'영어',e and (e[0],e[2]))
    if k and e:
        r=P.raw('/'+c%'KOREAN'); undcx(r); f=os.path.join(OUT,c%'ENGLISH'); os.makedirs(os.path.dirname(f),exist_ok=True); open(f,'wb').write(r)
for f in ('item','menu'):
    d={}
    for l in ('KOREAN','ENGLISH'): d[l]={x['id']:fmg(x['data'])[2] for x in bnd(P.get('/msg/%s/%s.msgbnd.dcx'%(l,f)))[2]}
    miss=[(i,s,v) for i,M in d['ENGLISH'].items() for s,v in M.items() if v and v.strip() and not (d['KOREAN'].get(i,{}).get(s) or '').strip()]
    print(f,'묶음 수',len(d['KOREAN']),len(d['ENGLISH']),'한글이 빈 글',len(miss),[ (i,s,v[:30]) for i,s,v in miss[:6]])
