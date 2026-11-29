#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
"""更新清单签名的主机测试：设备端 C 代码拼出的消息必须与 Python 签名端逐字节一致；签名能验过、篡改后验不过。
Host test for update-manifest signing: the message built by the device C code must equal the Python signer's byte for byte;
a signature verifies, and a tampered manifest does not.
用法 / Usage: test_update_signature.py <sigmsg_tool binary> <workdir>
"""
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "release"))
import sigmsg  # noqa: E402

tool, work = sys.argv[1], sys.argv[2]
os.makedirs(work, exist_ok=True)
key = os.path.join(work, "test-key.pem")
open(key, "wb").write(sigmsg.openssl("ecparam", "-name", "prime256v1", "-genkey", "-noout"))

SAMPLE = {
    "version": "9.9.9", "min_version": "0.9.0", "published": "2026-11-29",
    "notes": "· 第一条：中文 + emoji-free\n· 第二条 \"引号\" 和 \\反斜杠\napp.url=假冒的字段\n",
    "app": {"url": "https://example.test/AJie-9.9.9-app.bin", "sha256": "a" * 64, "size": 3358048,
            "mirrors": ["https://m1.test/x.bin", "https://m2.test/x.bin"]},
    "assets": {"url": "https://example.test/AJie-9.9.9-assets.bin", "sha256": "b" * 64, "size": 2383872, "tag": "9.9.9"},
    "bootloader_changed": True,
}


def c_message(obj):
    p = os.path.join(work, "m.json")
    json.dump(obj, open(p, "w", encoding="utf-8"), ensure_ascii=False)
    return subprocess.run([tool, p], check=True, capture_output=True).stdout


def check(cond, what):
    if not cond:
        print("FAIL:", what)
        sys.exit(1)
    print("ok  :", what)


# 1) 设备端消息 == Python 消息（含带换行的 notes、unicode、缺字段、布尔、数字）
for name, obj in (("full", SAMPLE),
                  ("no bootloader field", {k: v for k, v in SAMPLE.items() if k != "bootloader_changed"}),
                  ("no assets", {k: v for k, v in SAMPLE.items() if k != "assets"}),
                  ("empty notes", dict(SAMPLE, notes=""))):
    check(c_message(obj) == sigmsg.message(obj), f"C and Python messages agree ({name})")

# 2) 签名通过；改任何被签名字段都验不过；mirrors 不在被签名范围内
msg = sigmsg.message(SAMPLE)
sig = sigmsg.sign(key, msg)
check(len(sig) == 64, "raw signature is 64 bytes")
check(sigmsg.verify(key, msg, sig), "signature verifies")
for field, mut in (("version", lambda o: o.update(version="9.9.8")),
                   ("notes", lambda o: o.update(notes=o["notes"] + "x")),
                   ("app.sha256", lambda o: o["app"].update(sha256="c" * 64)),
                   ("app.size", lambda o: o["app"].update(size=1)),
                   ("assets.tag", lambda o: o["assets"].update(tag="0.0.0")),
                   ("bootloader_changed", lambda o: o.update(bootloader_changed=False))):
    o = json.loads(json.dumps(SAMPLE))
    mut(o)
    check(not sigmsg.verify(key, c_message(o), sig), f"tampered {field} is rejected")
o = json.loads(json.dumps(SAMPLE))
o["app"]["mirrors"] = ["https://other.test/y.bin"]
check(sigmsg.verify(key, c_message(o), sig), "changing mirrors does not break the signature (the hash covers the content)")
bad = bytearray(sig)
bad[5] ^= 1
check(not sigmsg.verify(key, msg, bytes(bad)), "a flipped signature bit is rejected")

# 3) DER <-> raw 往返，含高位为 1 和前导 0 的情形
for _ in range(50):
    raw = sigmsg.sign(key, os.urandom(32))
    check_ok = sigmsg.der_to_raw(sigmsg.raw_to_der(raw)) == raw
    if not check_ok:
        check(False, "DER/raw round trip")
print("ok  : DER/raw round trip x50")

# 4) sign_manifest.py 端到端
mp = os.path.join(work, "update.json")
json.dump(SAMPLE, open(mp, "w", encoding="utf-8"), ensure_ascii=False)
env = dict(os.environ, AJIE_SIGN_KEY=key)
subprocess.run([sys.executable, os.path.join(HERE, "release", "sign_manifest.py"), mp], check=True, env=env, capture_output=True)
signed = json.load(open(mp, encoding="utf-8"))
check(len(signed.get("signature", "")) == 128, "sign_manifest.py writes a 128-hex signature")
check(subprocess.run([sys.executable, os.path.join(HERE, "release", "sign_manifest.py"), mp, "--verify"], env=env,
                     capture_output=True).returncode == 0, "sign_manifest.py --verify accepts it")
signed["version"] = "1.0.0"
json.dump(signed, open(mp, "w", encoding="utf-8"), ensure_ascii=False)
check(subprocess.run([sys.executable, os.path.join(HERE, "release", "sign_manifest.py"), mp, "--verify"], env=env,
                     capture_output=True).returncode != 0, "sign_manifest.py --verify rejects a tampered manifest")
print("signature tests: all passed")
