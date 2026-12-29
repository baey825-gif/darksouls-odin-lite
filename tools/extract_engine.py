# SPDX-License-Identifier: GPL-3.0-only
# 공식 Bonfire v0.6.2 앱 파일에서 엔진 부품(.so)을 꺼낸다. 실행부 libds1pc.so 는 만드는 소스가 다 공개되어 있지 않아 이렇게 쓴다.
#   python extract_engine.py <Bonfire-v0.6.2.apk> <앱 소스>/app/src/main/jniLibs/arm64-v8a
import sys,zipfile,os
if len(sys.argv)!=3: sys.exit('python extract_engine.py <Bonfire-v0.6.2.apk> <jniLibs/arm64-v8a>')
SKIP=('libbb','libgame_ds2','libpkgtool','libVkLayer','libc++_bbrt','libandroidx.')  # 다크 소울 2, 3 용과 앱이 스스로 넣는 것
z=zipfile.ZipFile(sys.argv[1]); os.makedirs(sys.argv[2],exist_ok=True); n=0
for i in z.infolist():
    f=i.filename.split('/')[-1]
    if i.filename.startswith('lib/arm64-v8a/') and f and not f.startswith(SKIP):
        open(os.path.join(sys.argv[2],f),'wb').write(z.read(i)); print(f,i.file_size); n+=1
if not os.path.isfile(os.path.join(sys.argv[2],'libds1pc.so')): sys.exit('libds1pc.so 가 없습니다. 공식 v0.6.2 앱 파일이 맞는지 보십시오.')
print(n,'개')
