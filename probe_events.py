"""Compare Codex App Server notifications with two read-only quota checks."""
import json, queue, subprocess, threading, time, sys

def summary(q):
    return tuple((q.get(k) or {}).get("usedPercent") for k in ("primary","secondary"))

def probe(seconds):
    p=subprocess.Popen(["codex.exe","app-server","--listen","stdio://"],
                       stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.DEVNULL)
    messages=queue.Queue()
    def reader():
        try:
            for line in p.stdout:
                messages.put(json.loads(line))
        finally:
            messages.put(None)
    threading.Thread(target=reader,daemon=True).start()
    def send(**msg):
        p.stdin.write((json.dumps(msg)+"\n").encode())
        p.stdin.flush()
    events=[]
    def wait(req,timeout):
        until=time.monotonic()+timeout
        while True:
            try: msg=messages.get(timeout=max(0,until-time.monotonic()))
            except queue.Empty:
                if req is None: return
                raise RuntimeError("Timed out waiting for Codex")
            if msg is None: raise RuntimeError("App Server stopped")
            if msg.get("method")=="account/rateLimits/updated":
                q=msg["params"]["rateLimits"]
                events.append((time.strftime("%H:%M:%S"),q.get("limitId"),summary(q)))
                print("Event",events[-1],flush=True)
            if req is not None and msg.get("id")==req:
                if "result" not in msg: raise RuntimeError("Codex read failed")
                return msg["result"]
    def read(i):
        send(method="account/rateLimits/read",id=i,params={})
        q=wait(i,20)["rateLimits"]
        print(time.strftime("%H:%M:%S"),"used % (5h, week)",summary(q),flush=True)
        return summary(q)
    try:
        send(method="initialize",id=1,params={"clientInfo":{"name":"codex_meter","version":"1.0"}})
        wait(1,20)
        send(method="initialized")
        start=read(2)
        wait(None,1)
        events.clear()
        print("Listening without polling for",seconds,"seconds",flush=True)
        wait(None,seconds)
        observed=events.copy()
        finish=read(3)
        print("Changed:",start!=finish,"Events during passive window:",len(observed),flush=True)
    finally:
        p.stdin.close()
        try: p.wait(timeout=3)
        except subprocess.TimeoutExpired: p.kill();p.wait()

if __name__=="__main__":
    probe(int(sys.argv[1]) if len(sys.argv)>1 else 120)
