import json,sys,urllib.parse,http.server,time
# 用法 / Usage: python3 tools/web_mock_server.py <path-to-the-page.html>  (mock of the device transfer-page API for browser tests)
HTML=sys.argv[1] if len(sys.argv)>1 else "upload.html"
BOOKS=[{"name":f"{t}.epub","size":s,"mtime":1764000000+i*86400} for i,(t,s) in enumerate([("三体",2300000),("明朝那些事儿",5100000),("人间词话",310000),("浮生六记",420000),("红楼梦",3600000),("资治通鉴",9800000),("围城",1200000)])]
ST={"state":3}
UPD={"state":3,"current":"0.11.0","version":"0.12.0","date":"2026-11-29","notes":"· 阅读：电源键翻页、点击分区、EPUB 脚注弹窗、阅读背景\n· 排版：TXT 自动排版、两端对齐、避头尾\n· 显示：全局夜间反色、清晰/柔和两档\n· 系统：在线更新可看更新说明","bootloader_changed":True,"skipped":False,"busy":False,"can_cancel":False,"phase":0,"pct":0,"msg":"","url":"https://veradroid.wenjin.jp/static/ajie/update.json"}
def J(h,obj,code=200):
    b=json.dumps(obj,ensure_ascii=False).encode();h.send_response(code);h.send_header("Content-Type","application/json; charset=utf-8");h.send_header("Content-Length",str(len(b)));h.end_headers();h.wfile.write(b)
class H(http.server.BaseHTTPRequestHandler):
    def log_message(self,*a):pass
    def do_GET(self):
        u=urllib.parse.urlparse(self.path);q=urllib.parse.parse_qs(u.query);p=u.path
        if p=="/":
            b=open(HTML,"rb").read();self.send_response(200);self.send_header("Content-Type","text/html; charset=utf-8");self.send_header("Content-Length",str(len(b)));self.end_headers();self.wfile.write(b);return
        if p=="/info":return J(self,{"is_flash":False,"free_bytes":28000000000,"file_limit":0,"mode":"sta","wifi_configured":True,"wifi_ssid":"HomeWiFi","root":"/sdcard/books","fonts_enabled":True,"font_limit":20000000,"screensaver_enabled":True,"screensaver_limit":2097152,"firmware":"AJie","version":"0.12.0","assets_ok":True,"total_bytes":32000000000})
        if p=="/books":
            qq=(q.get("q") or [""])[0]
            items=[b for b in BOOKS if qq in b["name"]]
            return J(self,{"root":"/sdcard/books","root_label":"TF 卡","total":len(items),"bytes":sum(b["size"] for b in items),"pages":1,"page":0,"items":items})
        if p=="/ajie":
            k=(q.get("k") or [""])[0]
            if k=="dash":return J(self,{"ver":"0.12.0","bat":86,"books":len(BOOKS),"recent":{"title":"明朝那些事儿","pct":23},"update":{"avail":True,"version":"0.12.0"},"tasks":{"book":True,"city":False,"saver":False,"update":True}})
            if k=="upd":return J(self,UPD)
            return J(self,{"error":"mock"},404)
        if p=="/screensaver":return J(self,{"root":"/sdcard/.ajie/overlay" if q.get("dir") else "/sdcard/screensaver","limit":2097152,"total":0,"items":[]})
        if p=="/firmware":return J(self,{"next":True,"slot":"ota_0","rollback":True,"assets":"0.12.0","version":"0.12.0"})
        if p in("/settings","/stats","/countdown","/fonts"):return J(self,{"error":"mock"},404)
        return J(self,{"error":"mock"},404)
    def do_POST(self):
        n=int(self.headers.get("Content-Length") or 0);body=self.rfile.read(n)
        u=urllib.parse.urlparse(self.path);q=urllib.parse.parse_qs(u.query)
        if u.path=="/ajie" and (q.get("k") or [""])[0]=="upd_cmd":
            c=json.loads(body).get("cmd")
            if c=="install":UPD.update(state=5,phase=1,pct=0,busy=True,can_cancel=True)
            if c=="skip":UPD.update(skipped=True,state=2)
            if c=="check":UPD.update(state=3)
            return J(self,{"ok":True})
        return J(self,{"ok":True})
    do_PUT=do_POST
    def do_DELETE(self):return J(self,{"ok":True})
http.server.ThreadingHTTPServer(("127.0.0.1",8777),H).serve_forever()
