"""Offline regression: no live keys, remote servers, or user session files."""
import ctypes as C
from ctypes import wintypes as W
import json, os, subprocess as sp, sys, tempfile, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

class API(BaseHTTPRequestHandler):
    requests=[]
    def log_message(self,*a): pass
    def do_POST(self):
        assert self.path=='/v1/chat/completions' and self.headers['Authorization']=='Bearer offline#test'
        req=json.loads(self.rfile.read(int(self.headers['Content-Length'])))
        msgs=req['messages']; q=[m['content'] for m in msgs if m['role']=='user'][-1]
        API.requests.append((q,len(msgs),len(json.dumps(req))))
        if q=='hold': time.sleep(1.2)
        if q=='error':self.send_error(503);return
        msg={'role':'assistant','content':'收到：'+q+' ✓'}
        if q=='empty': msg['content']=''
        if q=='context':msg['content']='|'.join(m['content'] for m in msgs if m['role']=='user')
        if q in ('tools','deny','duplicate','invalid'):
            if msgs[-1]['role']=='user':
                args='{}' if q=='tools' else ('{' if q=='invalid' else '{"path":"."}')
                calls=[dict(id='c'+str(i if q!='duplicate' else 0),type='function',function=dict(name='system_status' if q=='tools' else 'list_dir',arguments=args)) for i in range(3)]
                msg.update(content=None,tool_calls=calls,reasoning_content='temporary-opaque-provider-field')
            else:
                assert [m['tool_call_id'] for m in msgs[-3:]]==['c0','c1','c2']
                assert msgs[-4]['reasoning_content']=='temporary-opaque-provider-field'
                assert all(('可用内存' if q=='tools' else '失败') in m['content'] for m in msgs[-3:])
                msg['content']='tools-ok'
        body=json.dumps(dict(choices=[dict(message=msg,finish_reason='stop')])).encode()
        if q=='malformed':body=b'['*12000+b']'*12000
        if q=='oversize':body=b'x'*(4194304+2)
        try:
            self.send_response(200); self.send_header('Content-Type','application/json');self.send_header('Content-Length',str(len(body)));self.end_headers()
            self.wfile.write(body)
        except (ConnectionError,OSError):pass

def check_gui(exe,common):
    u=C.WinDLL('user32',use_last_error=True)
    enum=C.WINFUNCTYPE(W.BOOL,W.HWND,W.LPARAM)
    u.EnumWindows.argtypes=[enum,W.LPARAM];u.GetDlgItem.argtypes=[W.HWND,C.c_int];u.GetDlgItem.restype=W.HWND
    u.GetWindowThreadProcessId.argtypes=[W.HWND,C.POINTER(W.DWORD)]
    u.SendMessageW.argtypes=[W.HWND,W.UINT,W.WPARAM,W.LPARAM];u.SendMessageW.restype=W.LPARAM
    u.PostMessageW.argtypes=u.SendMessageW.argtypes
    msg=u.SendMessageW
    startup=sp.STARTUPINFO();startup.dwFlags=sp.STARTF_USESHOWWINDOW;startup.wShowWindow=0
    p=sp.Popen([str(exe),'--session','gui']+common,startupinfo=startup)
    try:
        wins=[]
        @enum
        def cb(h,l):
            pid=W.DWORD();u.GetWindowThreadProcessId(h,C.byref(pid))
            if pid.value==p.pid and u.GetDlgItem(h,106): wins.append(h)
            return True
        for _ in range(120):
            u.EnumWindows(cb,0)
            if wins:break
            time.sleep(.05)
        assert wins,'GUI not created';h=wins[0];edit=u.GetDlgItem(h,106);out=u.GetDlgItem(h,107)
        def text(ctrl):
            b=C.create_unicode_buffer(100000);msg(ctrl,13,len(b),C.addressof(b));return b.value
        def wait(s):
            for _ in range(150):
                if s in text(out):return
                time.sleep(.04)
            raise AssertionError('GUI missing '+s+': '+text(out)[-300:])
        msg(h,273,110,0);wait('可用内存')
        b=C.create_unicode_buffer('中文输入法测试\r\n第二行 🌿');msg(edit,12,0,C.addressof(b));assert '第二行 🌿' in text(edit)
        msg(edit,0x10D,0,0);msg(edit,0x10E,0,0);u.PostMessageW(h,273,103,0);wait('收到：中文输入法测试');time.sleep(.15)
        assert text(out).index('你 ›')<text(out).index('助手 ›')
        msg(out,0xB1,0,-1); assert (msg(out,0xB0,0,0)>>16)>0
        msg(h,273,101,0);assert '中文输入法测试' not in text(out)
        b=C.create_unicode_buffer('hold');msg(edit,12,0,C.addressof(b));u.PostMessageW(h,273,103,0)
        wait('你 › hold');u.PostMessageW(h,273,104,0);wait('已停止')
        u.PostMessageW(h,16,0,0);assert p.wait(5)==0
    finally:
        if p.poll() is None:p.kill();p.wait()

def suite(arch):
    root=Path(__file__).resolve().parents[1]/'build'/arch; exe=root/'ess-cli.exe'
    with tempfile.TemporaryDirectory() as tmp:
        tmp=Path(tmp);store=tmp/'会话';cfg=tmp/'配置.toml'
        cfg.write_text('\ufeffapi_key = "offline#test" # comment\nbase_url = "http://127.0.0.1:%d/v1/"\nmodel="test"\nelevation_mode="T"\nmax_turns=6\nshow_reasoning=false\n'%server.server_port,encoding='utf-8')
        common=['--config',str(cfg),'--session-dir',str(store)]
        def run(*args,stdin='',rc=0):
            proc=sp.run([str(exe)]+common+list(args),input=stdin.encode(),stdout=sp.PIPE,stderr=sp.STDOUT,timeout=65)
            out=proc.stdout.decode('utf-8');assert proc.returncode==rc,(args,proc.returncode,out[-500:]);return out
        def ask(s,q,rc=0):return run('--session',s,'--prompt',q,rc=rc)
        assert '可用内存' in run('--selftest')
        assert '收到：中文🌿' in ask('a','中文🌿');assert '中文🌿|context' in ask('a','context')
        assert '中文🌿' not in ask('b','context')
        assert '中文🌿' in run('--session','b',stdin='\n/new next\n/switch a\n/history\n/exit\n')
        assert 'tools-ok' in ask('a','tools') and 'tools-ok' in ask('a','deny') and 'tools-ok' in ask('a','invalid')
        for q in ('error','empty','malformed','oversize','duplicate'):assert '未完成' in ask('a',q,2)
        assert 'error' not in ask('a','context')
        out=run('--session','batch',stdin='\n'+'\n'.join('任务'+str(i) for i in range(250))+'\n\n/exit\n')
        assert out.count('收到：任务')==250 and max(n for q,n,size in API.requests if q.startswith('任务'))<=66
        assert len(json.loads((store/'s-batch.json').read_text(encoding='utf8')))==200
        assert '未完成' in run('--session','batch',stdin='error\n继续工作\n/exit\n',rc=2)
        assert '收到：继续工作' in run('--session','batch',stdin='/history\n/exit\n')
        assert '会话名' in run('--session','../bad',rc=1)
        bad=store/'s-damaged.json';bad.write_bytes(b'[{');assert '损坏' in run('--session','damaged',rc=1);assert bad.read_bytes()==b'[{'
        proc=sp.Popen([str(exe)]+common+['--session','crash','--prompt','hold'],stdout=sp.PIPE)
        for _ in range(100):
            if API.requests[-1][0]=='hold':break
            time.sleep(.015)
        assert '占用' in run('--session','crash',rc=1);proc.kill();proc.wait();count=len(API.requests)
        assert '上次任务中断' in run('--session','crash',stdin='/exit\n');assert len(API.requests)==count
        assert '收到：恢复' in ask('crash','恢复')
        check_gui(root/'ess-agent.exe',common)
        for p in store.glob('*.json'):
            s=p.read_text(encoding='utf-8');assert 'offline#test' not in s and 'temporary-opaque' not in s
        print(arch,'PASS: 250 turns, bounded context/storage, error recovery, tools, lock, interrupted restart, Unicode GUI and CLI',flush=True)

if __name__=='__main__':
    server=ThreadingHTTPServer(('127.0.0.1',0),API);threading.Thread(target=server.serve_forever,daemon=True).start()
    try:
        for arch in sys.argv[1:] or ['x86','x64']:suite(arch)
    finally:server.shutdown();server.server_close()
