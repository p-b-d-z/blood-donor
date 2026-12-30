#!/usr/bin/env python3
"""Minimal S3-compatible + STS mock server that verifies AWS Signature V4 on every request."""
import hashlib
import os
import hmac
import json
import sys
import threading
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from xml.sax.saxutils import escape

ACCESS_KEY = "TESTACCESSKEY"
SECRET_KEY = "TESTSECRETKEY0123456789abcdef"
REGION = "us-east-1"
BUCKET = "test-bucket"
TEMP_CREDS = {}  # access_key_id -> (secret, session_token)
OBJECTS = {}     # (bucket, key) -> bytes
LOCK = threading.Lock()


def sign(key, msg):
    return hmac.new(key, msg.encode(), hashlib.sha256).digest()


def signing_key(secret, date_stamp, region, service):
    k_date = sign(("AWS4" + secret).encode(), date_stamp)
    k_region = sign(k_date, region)
    k_service = sign(k_region, service)
    return sign(k_service, "aws4_request")


def verify_sigv4(method, raw_path, raw_query, headers, secret_for):
    auth = headers.get("authorization", "")
    if not auth.startswith("AWS4-HMAC-SHA256 "):
        return "missing authorization"
    parts = {}
    for item in auth[len("AWS4-HMAC-SHA256 "):].split(","):
        item = item.strip()
        if "=" in item:
            k, v = item.split("=", 1)
            parts[k.strip()] = v.strip()
    credential = parts.get("Credential", "").split("/")
    if len(credential) != 5:
        return "bad credential scope"
    ak, date_stamp, region, service, term = credential
    secret = secret_for(ak)
    if not secret:
        return f"unknown access key {ak}"
    signed_headers = parts.get("SignedHeaders", "").split(";")
    sig = parts.get("Signature", "")
    # Canonical query: re-encode pairs in sorted order.
    pairs = urllib.parse.parse_qsl(raw_query, keep_blank_values=True)
    pairs.sort(key=lambda kv: (urllib.parse.quote(kv[0], safe="-_.~"), urllib.parse.quote(kv[1], safe="-_.~")))
    canon_query = "&".join(f"{urllib.parse.quote(k, safe='-_.~')}={urllib.parse.quote(v, safe='-_.~')}" for k, v in pairs)
    canon_headers = ""
    for h in signed_headers:
        canon_headers += f"{h}:{headers.get(h, '').strip()}\n"
    payload_hash = headers.get("x-amz-content-sha256", "")
    canon_req = "\n".join([method, raw_path, canon_query, canon_headers, ";".join(signed_headers), payload_hash])
    scope = f"{date_stamp}/{region}/{service}/aws4_request"
    sts = "\n".join(["AWS4-HMAC-SHA256", headers.get("x-amz-date", ""), scope, hashlib.sha256(canon_req.encode()).hexdigest()])
    key = signing_key(secret, date_stamp, region, service)
    expected = hmac.new(key, sts.encode(), hashlib.sha256).hexdigest()
    if not hmac.compare_digest(expected, sig):
        if os.environ.get("MOCK_DEBUG"):
            sys.stderr.write("CANON:\n" + canon_req + "\n---\nCANON_QUERY=%r\nSIGNED=%r\nHDRS=%r\n" % (canon_query, ";".join(signed_headers), {k: headers.get(k) for k in signed_headers}))
        return "signature mismatch"
    return None


def list_xml(bucket, prefix, max_keys, token):
    with LOCK:
        keys = sorted(k for (b, k) in OBJECTS if b == bucket and k.startswith(prefix))
    start = int(token) if token else 0
    window = keys[start:start + max_keys]
    truncated = start + max_keys < len(keys)
    next_token = str(start + max_keys) if truncated else ""
    out = ['<?xml version="1.0" encoding="UTF-8"?><ListBucketResult xmlns="http://s3.amazonaws.com/doc/2006-03-01/">']
    out.append(f"<Name>{escape(bucket)}</Name><Prefix>{escape(prefix)}</Prefix><KeyCount>{len(window)}</KeyCount><MaxKeys>{max_keys}</MaxKeys><IsTruncated>{'true' if truncated else 'false'}</IsTruncated>")
    if next_token:
        out.append(f"<NextContinuationToken>{next_token}</NextContinuationToken>")
    for k in window:
        data = OBJECTS[(bucket, k)]
        out.append(f"<Contents><Key>{escape(k)}</Key><Size>{len(data)}</Size><ETag>\"{hashlib.md5(data).hexdigest()}\"</ETag></Contents>")
    out.append("</ListBucketResult>")
    return "".join(out).encode()


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "MockS3/1.0"

    def log_message(self, fmt, *args):
        sys.stderr.write("[mock-s3] " + (fmt % args) + "\n")

    def _headers(self):
        return {k.lower(): v for k, v in self.headers.items()}

    def _secret_for(self, ak):
        if ak == ACCESS_KEY:
            return SECRET_KEY
        if ak in TEMP_CREDS:
            return TEMP_CREDS[ak][0]
        return None

    def _reply(self, status, body=b"", ctype="application/xml", extra=None):
        self.send_response(status)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        if self.command != "HEAD" and body:
            self.wfile.write(body)

    def _error(self, status, code, message):
        body = f'<?xml version="1.0" encoding="UTF-8"?><Error><Code>{code}</Code><Message>{escape(message)}</Message></Error>'.encode()
        self._reply(status, body)

    def handle_one_request(self):
        try:
            super().handle_one_request()
        except (ConnectionResetError, BrokenPipeError):
            pass

    def _handle(self, method):
        length = int(self.headers.get("Content-Length", "0") or "0")
        body = self.rfile.read(length) if length else b""
        headers = self._headers()
        path_q = self.path
        raw_path, _, raw_query = path_q.partition("?")
        host_header = headers.get("host", "")
        is_sts = self.server.role == "sts"

        if is_sts:
            err = verify_sigv4(method, raw_path, raw_query, headers, self._secret_for)
            if err:
                sys.stderr.write(f"[mock-sts] sigv4 FAIL {err}\n")
                return self._error(403, "SignatureDoesNotMatch", err)
            form = dict(urllib.parse.parse_qsl(body.decode(), keep_blank_values=True))
            if form.get("Action") != "AssumeRole" or not form.get("RoleArn"):
                return self._error(400, "InvalidAction", "expected AssumeRole")
            ak = "ASIA" + hashlib.sha1((form.get("RoleSessionName", "") + str(len(TEMP_CREDS))).encode()).hexdigest()[:16].upper()
            sk = hashlib.sha256(("secret" + ak).encode()).hexdigest()
            token = hashlib.sha256(("token" + ak).encode()).hexdigest()
            with LOCK:
                TEMP_CREDS[ak] = (sk, token)
            xml = f'''<AssumeRoleResponse xmlns="https://sts.amazonaws.com/doc/2011-06-15/"><AssumeRoleResult><Credentials><AccessKeyId>{ak}</AccessKeyId><SecretAccessKey>{sk}</SecretAccessKey><SessionToken>{token}</SessionToken><Expiration>2030-01-01T00:00:00Z</Expiration></Credentials><AssumedRoleUser><Arn>{escape(form.get("RoleArn"))}/{escape(form.get("RoleSessionName",""))}</Arn></AssumedRoleUser></AssumeRoleResult></AssumeRoleResponse>'''.encode()
            return self._reply(200, xml)

        # SigV4 verification.
        err = verify_sigv4(method, raw_path, raw_query, headers, self._secret_for)
        if err:
            sys.stderr.write(f"[mock-s3] sigv4 FAIL {method} {path_q}: {err}\n")
            return self._error(403, "SignatureDoesNotMatch", err)

        q = dict(urllib.parse.parse_qsl(raw_query, keep_blank_values=True))
        segs = raw_path.lstrip("/").split("/", 1)
        if len(segs) == 0 or not segs[0]:
            return self._error(400, "InvalidRequest", "bucket missing")
        bucket = urllib.parse.unquote(segs[0])
        key = urllib.parse.unquote(segs[1]) if len(segs) > 1 else ""
        if bucket != BUCKET:
            return self._error(404, "NoSuchBucket", "no such bucket")

        if method == "GET" and q.get("list-type") == "2":
            prefix = q.get("prefix", "")
            max_keys = int(q.get("max-keys", "1000"))
            xml = list_xml(bucket, prefix, max_keys, q.get("continuation-token", ""))
            return self._reply(200, xml)

        if method == "PUT":
            with LOCK:
                if headers.get("if-none-match") == "*" and (bucket, key) in OBJECTS:
                    return self._error(412, "PreconditionFailed", "object exists")
                OBJECTS[(bucket, key)] = body
            etag = hashlib.md5(body).hexdigest()
            return self._reply(200, b"", "application/xml", {"ETag": f'"{etag}"'})

        if method in ("GET", "HEAD"):
            with LOCK:
                data = OBJECTS.get((bucket, key))
            if data is None:
                return self._error(404, "NoSuchKey", "no such key")
            etag = hashlib.md5(data).hexdigest()
            if key.endswith(".json") or key.endswith(".txt"):
                ctype = "application/json"
            else:
                ctype = "application/octet-stream"
            self.send_response(200)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(data)))
            self.send_header("ETag", f'"{etag}"')
            self.end_headers()
            if method == "GET":
                self.wfile.write(data)
            return

        if method == "DELETE":
            with LOCK:
                OBJECTS.pop((bucket, key), None)
            return self._reply(204, b"")

        return self._error(405, "MethodNotAllowed", method)

    def do_GET(self):
        self._handle("GET")

    def do_HEAD(self):
        self._handle("HEAD")

    def do_PUT(self):
        self._handle("PUT")

    def do_POST(self):
        self._handle("POST")

    def do_DELETE(self):
        self._handle("DELETE")


def serve(port, role):
    srv = ThreadingHTTPServer(("127.0.0.1", port), Handler)
    srv.role = role
    srv.serve_forever()


if __name__ == "__main__":
    s3_port = int(sys.argv[1]) if len(sys.argv) > 1 else 19000
    sts_port = int(sys.argv[2]) if len(sys.argv) > 2 else 19001
    threading.Thread(target=serve, args=(sts_port, "sts"), daemon=True).start()
    print(json.dumps({"s3": f"http://127.0.0.1:{s3_port}", "sts": f"http://127.0.0.1:{sts_port}"}), flush=True)
    serve(s3_port, "s3")
