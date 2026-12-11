"""Checks core_test against Python (protobuf, gzip, SHA-1), then hostile_test: replies no honest server sends."""
import gzip, hashlib, os, random, resource, subprocess, sys, tempfile

exe = sys.argv[1]
hostile = sys.argv[2] if len(sys.argv) > 2 else None
fails = 0

def check(name, ok):
    global fails
    print(("ok   " if ok else "FAIL ") + name)
    fails += not ok

out = subprocess.run([exe, "pb"], capture_output=True, text=True).stdout.strip()
check("protobuf round trip", out == "OK")

rng = random.Random(1200)
samples = [b"", b"a", bytes(rng.randrange(256) for _ in range(70000)),
           (b"Steam friends list " * 4000), bytes(rng.choice(b"abc ") for _ in range(200000))]
for i, data in enumerate(samples):
    for level in (0, 1, 9):
        with tempfile.NamedTemporaryFile(delete=False) as f:
            f.write(gzip.compress(data, compresslevel=level))
        r = subprocess.run([exe, "gunzip", f.name], capture_output=True)
        os.unlink(f.name)
        check(f"gunzip sample {i} level {level}", r.returncode == 0 and r.stdout == data)

out = subprocess.run([exe, "misc"], capture_output=True, text=True).stdout.strip()
check("buffer limits and control characters", out == "OK")
r = subprocess.run([exe, "json"], capture_output=True, text=True)
check("JSON reader and HTML to text, broken and hostile input", r.returncode == 0 and r.stdout.strip() == "OK")
if r.returncode or r.stdout.strip() != "OK":
    print("     " + (r.stdout + r.stderr).strip().replace("\n", "\n     ")[:1500])

def temp(data):
    with tempfile.NamedTemporaryFile(delete=False) as f:
        f.write(data)
    return f.name

for n in (0, 3, 55, 56, 63, 64, 65, 119, 120, 1000):
    data = bytes(rng.randrange(256) for _ in range(n))
    name = temp(data)
    out = subprocess.run([exe, "sha1", name], capture_output=True, text=True).stdout.strip()
    os.unlink(name)
    check(f"sha1 of {n} bytes", out == hashlib.sha1(data).hexdigest())

bomb = temp(gzip.compress(bytes(64 << 20), compresslevel=9))  # 64 MB of zeros in about 64 KB
r = subprocess.run([exe, "gunzip", bomb, "1000000"], capture_output=True)
check("gunzip stops at its limit", r.returncode == 2 and len(r.stdout) == 0)

if hostile:
    def run(name, *args, stack_kb=None):
        def limits():
            if stack_kb:
                resource.setrlimit(resource.RLIMIT_STACK, (stack_kb * 1024, stack_kb * 1024))
        r = subprocess.run([hostile, *args], capture_output=True, text=True, errors="replace", preexec_fn=limits)
        good = r.returncode == 0 and "survived" in r.stdout
        check(name, good)
        if not good:
            print("     " + (r.stdout + r.stderr).strip().replace("\n", "\n     ")[:1500])
        return r

    run("picture server: negative chunk size", "chunk")
    run("picture server: Content-Length of 2 GB", "biglen")
    run("Steam server: Multi nested 5000 deep, 256 KB stack", "multi", "5000", stack_kb=256)
    run("Steam server: 64 MB gzip bomb", "bomb", bomb)
    run("Steam server: frame claiming almost 4 GB", "bigframe")
    run("Steam server: frame length over 4 GB", "hugeframe")
    run("Steam server: wrong WebSocket accept key", "badaccept")
    run("games list: odd entries, then 6000 games", "library")
    run("profile: someone else's first, then the right one", "profile")
    run("store: lists, search and a game page, odd and hostile", "store")
os.unlink(bomb)

sys.exit(1 if fails else 0)
