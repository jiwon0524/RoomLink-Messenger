import os,subprocess,time,tempfile, pathlib, shutil, hashlib
xd=os.environ.get('XDOTOOL') or shutil.which('xdotool')
if not xd: raise SystemExit('xdotool is required')
env=os.environ.copy(); procs=[]
def run(*args): return subprocess.check_output([xd,*map(str,args)],text=True,env=env).strip()
def key(w,k): run('key','--window',w,k)
def typ(w,s): run('type','--window',w,'--clearmodifiers','--delay','2',s)
def click(w,x,y): run('mousemove','--window',w,x,y); run('click',1)
def server():
 p=subprocess.Popen(['./roomlink-server','127.0.0.1','19311'],stderr=subprocess.PIPE,text=True); procs.append(p);time.sleep(.3);return p
try:
 s=server(); ws=[]
 for i in range(3):
  e=env.copy();e['XDG_DATA_HOME']=tempfile.mkdtemp(prefix='rl-gui-')
  p=subprocess.Popen(['./roomlink-client'],env=e);procs.append(p);time.sleep(.6)
  w=run('search','--onlyvisible','--pid',p.pid,'--name','RoomLink').splitlines()[-1]; ws.append((w,e['XDG_DATA_HOME']))
  run('windowmove',w,10+i*35,10+i*35);run('windowfocus',w);time.sleep(.2)
  click(w,75,65);key(w,'ctrl+a');typ(w,'127.0.0.1');key(w,'Tab');key(w,'ctrl+a');typ(w,'19311');key(w,'Tab');typ(w,'user'+str(i));key(w,'Tab');key(w,'ctrl+a');typ(w,'other' if i==2 else 'shared');key(w,'Tab');key(w,'Return');time.sleep(.8)
 print('STARTED',ws,flush=True)
 w,_=ws[0];run('windowraise',w);run('windowfocus',w);click(w,550,617);typ(w,'integration-message');key(w,'Return');time.sleep(1)
 histories = [''.join(p.read_text() for p in pathlib.Path(d).rglob('*.log')) for _,d in ws]
 assert 'integration-message' in histories[0] and 'integration-message' in histories[1]
 assert 'integration-message' not in histories[2]
 print('room isolation and history: PASS',flush=True)
 # Send a binary file using the real GTK file chooser and receiver dialogs.
 binary = pathlib.Path(tempfile.mkdtemp(prefix='rl-source-')) / 'source.bin'; binary.write_bytes(bytes(range(256))*8)
 destination = pathlib.Path(tempfile.mkdtemp(prefix='rl-received-'))
 w,_=ws[0]; run('windowraise',w); run('windowfocus',w); click(w,220,617); time.sleep(1)
 run('key','ctrl+l'); run('type','--clearmodifiers',str(binary)); run('key','Return'); time.sleep(1)
 run('key','Return'); time.sleep(1)
 run('mousemove',500,315);run('click',1);run('type','--clearmodifiers','user1');run('mousemove',575,355);run('click',1);time.sleep(2)
 run('mousemove',660,415);run('click',1);time.sleep(1)
 folder = run('search','--onlyvisible','--name','저장할 폴더').splitlines()[-1]
 run('windowfocus',folder);run('key','ctrl+l');run('type','--clearmodifiers',str(destination));run('key','Return');time.sleep(1)
 run('mousemove',1180,878);run('click',1);time.sleep(3)
 files = [p for p in destination.iterdir() if p.is_file()]
 assert len(files) == 1
 assert hashlib.sha256(files[0].read_bytes()).digest() == hashlib.sha256(binary.read_bytes()).digest()
 print('GTK binary transfer and SHA-256: PASS',flush=True)
 s.terminate();s.wait(timeout=5);print('SERVER1',s.stderr.read(),flush=True)
 time.sleep(1);s2=server();time.sleep(4);print('SERVER2_RUNNING',s2.poll(),flush=True)
 s2.terminate();s2.wait(timeout=5); logs=s2.stderr.read(); print('SERVER2',logs,flush=True)
 for name,room in [('user0','shared'),('user1','shared'),('user2','other')]: assert f'[JOIN] {name} {room}' in logs
 assert s2.returncode == 0
 print('reconnection and room restoration: PASS',flush=True)
finally:
 for p in procs[::-1]:
  if p.poll() is None:p.terminate()
 for p in procs[::-1]:
  try:p.wait(timeout=4)
  except subprocess.TimeoutExpired:p.kill();p.wait()
