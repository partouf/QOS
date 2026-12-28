#!/usr/bin/env python3
"""A stand-in for the BinDist API (https://docs.bindist.eu/api/overview.html)
on the build machine, plain HTTP, for testing libbindist, pkg and
tools/pkg_publish.py without the real service (Docs/Packages.md).

  python3 -I tools/bindist_mock.py --store DIR [--port 8765] [--style docs|server]
      [--page-size 2] [--customer-key KEY] [--admin-key KEY]
      [--signature-check SECONDS] [--signature-fails]

QEMU's user network reaches it at http://10.0.2.2:PORT/v1. What it keeps
(applications, versions, files) is in DIR (state.json and files/), so it
survives a restart. It answers as the documentation shows (--style docs:
data.pagination {hasMore, nextCursor}, data.downloadUrl) or as the
open-source server's source does (--style server: meta.pagination {page,
hasNext}, data.url), in the envelope {"success", "data" | "error", "meta"}.

Customer calls (any key): GET /v1/applications (tag, tags, search, limit,
cursor, page), /v1/applications/ID, .../versions (X-Channel: Test shows
disabled ones), .../versions/V/files, /v1/downloads/url, POST
/v1/downloads/share; the "pre-signed" URLs are /storage/TOKEN (no key,
refused with one, as S3 refuses a second authorisation), share links
/v1/downloads/share/TOKEN. Admin calls (the admin key): POST
/v1/management/applications, DELETE /v1/management/applications/ID, POST
/v1/management/upload (multipart, as documented: applicationId, version,
releaseNotes, fileType, file, a second file joins the version; or JSON with
the file in base64, as the hosted service takes it: one file per version,
a second is 409 CONFLICT), the large-file flow (POST .../upload/large-url,
PUT to its /upload/ID, POST .../upload/large-complete; the type from the
name's extension, as the service sets it), PATCH
/v1/applications/ID/versions/V (isEnabled, releaseNotes). New versions
start disabled, as on the service. With --signature-check enabling one is
refused (409 SIGNATURE_PENDING) until SECONDS after it was first asked; with
--signature-fails then with SIGNATURE_REQUIRED (nothing is really checked).
"""
import argparse
import base64
import email.parser
import email.policy
import hashlib
import http.server
import json
import pathlib
import re
import secrets
import sys
import threading
import time
import urllib.parse
import uuid

ID_PATTERN = re.compile(r"^[a-z0-9-]{3,50}$")
VERSION_PATTERN = re.compile(r"^[a-zA-Z0-9._-]{1,50}$")
FILE_TYPES = ("MAIN", "DEPENDENCY", "CONFIGURATION", "DOCUMENTATION")


def now():
	return time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())


class Store:
	"""The applications, their versions and files, kept in a directory"""

	def __init__(self, directory):
		self.directory = pathlib.Path(directory)
		(self.directory / "files").mkdir(parents=True, exist_ok=True)
		self.path = self.directory / "state.json"
		self.lock = threading.Lock()
		self.state = json.loads(self.path.read_text()) if self.path.exists() else {"applications": {}, "tokens": {}}

	def save(self):
		temporary = self.path.with_suffix(".new")
		temporary.write_text(json.dumps(self.state, indent=1))
		temporary.replace(self.path)

	def file_path(self, file_id):
		return self.directory / "files" / file_id


class Handler(http.server.BaseHTTPRequestHandler):
	server_version = "bindist-mock/1"
	protocol_version = "HTTP/1.1"

	# ---- answers ----

	def send_json(self, status, body):
		data = json.dumps(body).encode()
		self.send_response(status)
		self.send_header("Content-Type", "application/json")
		self.send_header("Content-Length", str(len(data)))
		self.end_headers()
		self.wfile.write(data)

	def success(self, data, status=200, pagination=None):
		meta = {"requestId": str(uuid.uuid4()), "version": "1.0.0"}
		if pagination is not None:
			meta["pagination"] = pagination
		self.send_json(status, {"success": True, "data": data, "meta": meta})

	def failure(self, status, code, message, details=None):
		error = {"code": code, "message": message, "timestamp": now(), **({"details": details} if details else {})}
		self.send_json(status, {"success": False, "error": error,
			"meta": {"requestId": str(uuid.uuid4()), "version": "1.0.0"}})

	def send_bytes(self, data, name):
		self.send_response(200)
		self.send_header("Content-Type", "application/octet-stream")
		self.send_header("Content-Disposition", 'attachment; filename="%s"' % name)
		self.send_header("Content-Length", str(len(data)))
		self.end_headers()
		self.wfile.write(data)

	def log_message(self, form, *arguments):
		sys.stderr.write("mock: " + (form % arguments) + "\n")

	# ---- requests ----

	def key(self):
		authorisation = self.headers.get("Authorization", "")
		if authorisation.startswith("Bearer "):
			return authorisation[len("Bearer "):]
		return self.headers.get("X-API-Key")

	def role(self):
		"""'admin', 'customer', or None (answered already)"""
		key = self.key()
		if key == self.server.admin_key:
			return "admin"
		if key == self.server.customer_key:
			return "customer"
		self.failure(401, "UNAUTHORIZED", "Missing or invalid API key")
		return None

	def body(self):
		length = int(self.headers.get("Content-Length", "0"))
		return self.rfile.read(length) if length else b""

	def is_test_channel(self):
		return self.headers.get("X-Channel", "").lower() == "test"

	def do_GET(self):
		url = urllib.parse.urlsplit(self.path)
		query = dict(urllib.parse.parse_qsl(url.query))
		parts = [urllib.parse.unquote(part) for part in url.path.strip("/").split("/")]
		if parts[:1] == ["storage"] and len(parts) == 2:
			return self.storage(parts[1])
		if parts[:3] == ["v1", "downloads", "share"] and len(parts) == 4 or parts[:3] == ["v1", "downloads", "d"] and len(parts) == 4:
			return self.shared(parts[3])
		role = self.role()
		if role is None:
			return
		store = self.server.store
		with store.lock:
			applications = store.state["applications"]
			if parts == ["v1", "applications"]:
				return self.list_applications(applications, query)
			if parts[:2] == ["v1", "applications"] and len(parts) >= 3:
				application = applications.get(parts[2])
				if application is None or application.get("deleted"):
					return self.failure(404, "NOT_FOUND", "Application '%s' not found" % parts[2])
				if len(parts) == 3:
					return self.success(self.application_view(application))
				if len(parts) == 4 and parts[3] == "versions":
					versions = [self.version_view(application, version) for version in application["versions"].values()
						if version.get("isEnabled") or self.is_test_channel()]
					return self.success({"versions": versions})
				if len(parts) == 6 and parts[3] == "versions" and parts[5] == "files":
					version = application["versions"].get(parts[4])
					if version is None:
						return self.failure(404, "NOT_FOUND", "Version '%s' not found" % parts[4])
					return self.success({"applicationId": application["applicationId"], "version": parts[4],
						"files": [self.file_view(item) for item in version["files"]]})
			if parts == ["v1", "downloads", "url"]:
				return self.download_url(applications, query)
		self.failure(404, "NOT_FOUND", "No route " + url.path)

	def do_POST(self):
		url = urllib.parse.urlsplit(self.path)
		parts = url.path.strip("/").split("/")
		role = self.role()
		if role is None:
			return
		store = self.server.store
		body = self.body()
		with store.lock:
			if parts == ["v1", "downloads", "share"]:
				return self.share(store, body)
			if role != "admin":
				return self.failure(403, "FORBIDDEN", "Admin access required")
			if parts == ["v1", "management", "applications"]:
				return self.create_application(store, body)
			if parts == ["v1", "management", "upload"]:
				if self.headers.get("Content-Type", "").startswith("application/json"):
					return self.upload_json(store, body)
				return self.upload(store, body)
			if parts == ["v1", "management", "upload", "large-url"]:
				return self.large_url(store, body)
			if parts == ["v1", "management", "upload", "large-complete"]:
				return self.large_complete(store, body)
		self.failure(404, "NOT_FOUND", "No route " + url.path)

	def do_PATCH(self):
		parts = [urllib.parse.unquote(part) for part in urllib.parse.urlsplit(self.path).path.strip("/").split("/")]
		role = self.role()
		if role is None:
			return
		if role != "admin":
			return self.failure(403, "FORBIDDEN", "Admin access required")
		store = self.server.store
		body = self.body()
		with store.lock:
			if len(parts) == 5 and parts[:2] == ["v1", "applications"] and parts[3] == "versions":
				application = store.state["applications"].get(parts[2])
				version = application and application["versions"].get(parts[4])
				if not version:
					return self.failure(404, "NOT_FOUND", "Version '%s' not found" % parts[4])
				changes = json.loads(body or b"{}")
				if "isEnabled" not in changes and "releaseNotes" not in changes:
					return self.failure(400, "VALIDATION_ERROR", "isEnabled or releaseNotes required")
				if changes.get("isEnabled"):
					since = self.server.checks.setdefault((parts[2], parts[4]), time.monotonic())
					if time.monotonic() - since < self.server.signature_check:
						return self.failure(409, "SIGNATURE_PENDING", "The signature is still being checked")
					if self.server.signature_fails:
						return self.failure(409, "SIGNATURE_REQUIRED", "The signature check failed",
							{"problems": [{"fileName": item["fileName"], "problem": "invalid"} for item in version["files"][:1]]})
				if "isEnabled" in changes:
					version["isEnabled"] = bool(changes["isEnabled"])
				if "releaseNotes" in changes:
					version["releaseNotes"] = changes["releaseNotes"] or ""
				version["updatedAt"] = now()
				store.save()
				return self.success({"message": "Version updated successfully", "applicationId": parts[2], "version": parts[4],
					"releaseNotes": version["releaseNotes"], "isActive": True, "isEnabled": version["isEnabled"],
					"updatedAt": version["updatedAt"]})
		self.failure(404, "NOT_FOUND", "No route")

	def do_PUT(self):
		parts = urllib.parse.urlsplit(self.path).path.strip("/").split("/")
		store = self.server.store
		body = self.body()
		with store.lock:
			pending = store.state.setdefault("pending", {})
			if len(parts) == 2 and parts[0] == "upload" and parts[1] in pending:
				store.file_path(parts[1]).write_bytes(body)
				pending[parts[1]]["stored"] = True
				store.save()
				self.send_response(200)
				self.send_header("Content-Length", "0")
				self.end_headers()
				return
		self.failure(403, "ACCESS_DENIED", "No such upload")

	def do_DELETE(self):
		parts = urllib.parse.urlsplit(self.path).path.strip("/").split("/")
		role = self.role()
		if role is None:
			return
		if role != "admin":
			return self.failure(403, "FORBIDDEN", "Admin access required")
		store = self.server.store
		with store.lock:
			if len(parts) == 4 and parts[:3] == ["v1", "management", "applications"]:
				application = store.state["applications"].get(parts[3])
				if application is None:
					return self.failure(404, "NOT_FOUND", "Application '%s' not found" % parts[3])
				application["deleted"] = True
				store.save()
				return self.success({"message": "Application deleted", "applicationId": parts[3], "deletedAt": now()})
		self.failure(404, "NOT_FOUND", "No route")

	# ---- the calls ----

	def application_view(self, application):
		return {key: application[key] for key in ("applicationId", "name", "description", "isActive", "createdAt",
			"updatedAt", "tags") if key in application}

	def version_view(self, application, version):
		view = {"versionId": application["applicationId"] + "-" + version["version"], "applicationId": application["applicationId"],
			"version": version["version"], "releaseNotes": version.get("releaseNotes", ""), "isActive": True,
			"isEnabled": version.get("isEnabled", False), "createdAt": version["createdAt"],
			"updatedAt": version.get("updatedAt", version["createdAt"]),
			"fileSize": sum(item["fileSize"] for item in version["files"]), "downloadCount": version.get("downloadCount", 0)}
		main = next((item for item in version["files"] if item["fileType"] == "MAIN"), None)
		if main is not None:
			view["checksum"] = self.checksum_view(main["checksum"])
		return view

	def checksum_view(self, hexdigest):
		return "sha256:" + hexdigest if self.server.style == "docs" else hexdigest

	def file_view(self, item):
		return {"fileId": item["fileId"], "fileName": item["fileName"], "fileType": item["fileType"],
			"fileSize": item["fileSize"], "checksum": self.checksum_view(item["checksum"]), "order": item["order"]}

	def list_applications(self, applications, query):
		tags = [tag for tag in (query.get("tags") or query.get("tag") or "").split(",") if tag]
		search = query.get("search", "").lower()
		chosen = sorted((app for app in applications.values() if not app.get("deleted")
			and (not tags or any(tag in app.get("tags", []) for tag in tags))
			and (not search or search in app["name"].lower() or search in app.get("description", "").lower())),
			key=lambda app: app["name"])
		limit = min(int(query.get("limit", "50")), 100, self.server.page_size)
		if self.server.style == "docs":
			start = int(query["cursor"]) if query.get("cursor", "").isdigit() else 0
			page = chosen[start:start + limit]
			more = start + limit < len(chosen)
			return self.success({"applications": [self.application_view(app) for app in page],
				"pagination": {"hasMore": more, "nextCursor": str(start + limit) if more else None}})
		number = max(int(query.get("page", "1")), 1)
		page = chosen[(number - 1) * limit:number * limit]
		return self.success({"applications": [self.application_view(app) for app in page], "isAdmin": False,
			"isFinancialAdmin": False}, pagination={"page": number, "limit": limit, "total": len(chosen),
			"hasNext": number * limit < len(chosen), "hasPrevious": number > 1})

	def find_file(self, applications, application_id, version_name, file_id):
		application = applications.get(application_id)
		if application is None or application.get("deleted"):
			return None, (404, "NOT_FOUND", "Application '%s' not found" % application_id)
		version = application["versions"].get(version_name)
		if version is None:
			return None, (404, "NOT_FOUND", "Version '%s' not found" % version_name)
		if not version.get("isEnabled") and not self.is_test_channel():
			return None, (403, "FORBIDDEN", "Version '%s' is not enabled for download" % version_name)
		files = version["files"]
		item = next((f for f in files if f["fileId"] == file_id), None) if file_id else \
			next((f for f in files if f["fileType"] == "MAIN"), files[0] if files else None)
		if item is None:
			return None, (404, "NOT_FOUND", "File '%s' not found in version '%s'" % (file_id, version_name))
		version["downloadCount"] = version.get("downloadCount", 0) + 1
		return item, None

	def storage_url(self, token):
		return "http://%s/storage/%s" % (self.headers.get("Host", "localhost"), token)

	def download_url(self, applications, query):
		item, problem = self.find_file(applications, query.get("applicationId"), query.get("version"), query.get("fileId"))
		if problem:
			return self.failure(*problem)
		token = secrets.token_urlsafe(12)
		store = self.server.store
		store.state["tokens"][token] = {"fileId": item["fileId"], "expires": time.time() + 1800, "shared": False}
		store.save()
		data = {"downloadId": str(uuid.uuid4()), "expiresAt": now(), "fileName": item["fileName"], "fileSize": item["fileSize"],
			"checksum": self.checksum_view(item["checksum"])}
		data["downloadUrl" if self.server.style == "docs" else "url"] = self.storage_url(token)
		self.success(data)

	def share(self, store, body):
		request = json.loads(body or b"{}")
		item, problem = self.find_file(store.state["applications"], request.get("applicationId"), request.get("version"),
			request.get("fileId"))
		if problem:
			return self.failure(*problem)
		minutes = int(request.get("expiresInMinutes", 30))
		if not 5 <= minutes <= 1440:
			return self.failure(400, "VALIDATION_ERROR", "expiresInMinutes must be 5 to 1440")
		token = secrets.token_urlsafe(12)
		store.state["tokens"][token] = {"fileId": item["fileId"], "expires": time.time() + 60 * minutes, "shared": True}
		store.save()
		self.success({"shareUrl": "http://%s/v1/downloads/share/%s" % (self.headers.get("Host", "localhost"), token),
			"expiresAt": now(), "token": token})

	def fetch_token(self, token, shared):
		store = self.server.store
		with store.lock:
			entry = store.state["tokens"].get(token)
			if entry is None or entry["expires"] < time.time() or entry["shared"] != shared:
				return None, None
			for application in store.state["applications"].values():
				for version in application["versions"].values():
					for item in version["files"]:
						if item["fileId"] == entry["fileId"]:
							return store.file_path(item["fileId"]).read_bytes(), item["fileName"]
		return None, None

	def storage(self, token):
		if self.headers.get("Authorization"):
			# as S3 answers a pre-signed URL fetched with a second authorisation
			return self.failure(400, "INVALID_ARGUMENT", "Only one auth mechanism allowed")
		data, name = self.fetch_token(token, False)
		if data is None:
			return self.failure(403, "ACCESS_DENIED", "Request has expired")
		self.send_bytes(data, name)

	def shared(self, token):
		data, name = self.fetch_token(token, True)
		if data is None:
			return self.failure(404, "NOT_FOUND", "Share link not found or expired")
		self.send_bytes(data, name)

	def create_application(self, store, body):
		request = json.loads(body or b"{}")
		application_id = request.get("applicationId", "")
		if not ID_PATTERN.match(application_id) or not request.get("name"):
			return self.failure(400, "VALIDATION_ERROR", "applicationId (3-50 of a-z, 0-9, -) and name required")
		existing = store.state["applications"].get(application_id)
		if existing is not None and not existing.get("deleted"):
			return self.failure(409, "CONFLICT", "Application '%s' already exists" % application_id)
		application = {"applicationId": application_id, "name": request["name"], "description": request.get("description", ""),
			"tags": request.get("tags", []), "isActive": True, "createdAt": now(), "updatedAt": now(), "versions": {}}
		store.state["applications"][application_id] = application
		store.save()
		self.success(self.application_view(application), 201)

	def add_file(self, store, application, version_name, file_name, file_type, data, file_id, notes):
		version = application["versions"].setdefault(version_name, {"version": version_name, "createdAt": now(),
			"isEnabled": False, "releaseNotes": notes, "files": []})
		checksum = hashlib.sha256(data).hexdigest()
		version["files"].append({"fileId": file_id, "fileName": file_name, "fileType": file_type, "fileSize": len(data),
			"checksum": checksum, "order": 1})
		application["updatedAt"] = now()
		store.save()
		return checksum

	def upload_json(self, store, body):
		"""As the hosted service and its open-source server take an upload:
		JSON, the file in base64, one file per version"""
		request = json.loads(body or b"{}")
		application = store.state["applications"].get(request.get("applicationId", ""))
		if application is None or application.get("deleted"):
			return self.failure(404, "NOT_FOUND", "Application '%s' not found" % request.get("applicationId"))
		version_name = request.get("version", "")
		if version_name in application["versions"]:
			return self.failure(409, "CONFLICT", "Version '%s' already exists for application '%s'"
				% (version_name, application["applicationId"]))
		data = base64.b64decode(request.get("fileContent", ""))
		file_id = str(uuid.uuid4())
		store.file_path(file_id).write_bytes(data)
		checksum = self.add_file(store, application, version_name, request.get("fileName", "file"),
			request.get("fileType", "MAIN"), data, file_id, request.get("releaseNotes", ""))
		self.success({"message": "Version created successfully", "versionId": application["applicationId"] + "-" + version_name,
			"applicationId": application["applicationId"], "version": version_name, "fileSize": len(data),
			"checksum": checksum}, 201)

	def large_url(self, store, body):
		"""The large-file flow as the server has it: the existing version is
		checked only here (so several URLs for one new version work)"""
		request = json.loads(body or b"{}")
		application = store.state["applications"].get(request.get("applicationId", ""))
		if application is None or application.get("deleted"):
			return self.failure(404, "NOT_FOUND", "Application '%s' not found" % request.get("applicationId"))
		if request.get("version") in application["versions"]:
			return self.failure(409, "CONFLICT", "Version '%s' already exists for application '%s'"
				% (request.get("version"), application["applicationId"]))
		upload_id = str(uuid.uuid4())
		store.state.setdefault("pending", {})[upload_id] = {"stored": False}
		store.save()
		self.success({"uploadId": upload_id, "uploadUrl": "http://%s/upload/%s" % (self.headers.get("Host", "localhost"),
			upload_id), "expiresAt": now()})

	def large_complete(self, store, body):
		request = json.loads(body or b"{}")
		upload_id = request.get("uploadId", "")
		pending = store.state.setdefault("pending", {})
		application = store.state["applications"].get(request.get("applicationId", ""))
		if application is None or upload_id not in pending:
			return self.failure(404, "NOT_FOUND", "No such upload")
		data = store.file_path(upload_id).read_bytes() if pending.pop(upload_id)["stored"] else b""
		name = request.get("fileName", "file")
		extension = name.rsplit(".", 1)[-1].lower()
		file_type = {"json": "CONFIGURATION", "md": "DOCUMENTATION", "txt": "DOCUMENTATION"}.get(extension, "MAIN")
		version_name = request.get("version", "")
		checksum = self.add_file(store, application, version_name, name, file_type, data, upload_id,
			request.get("releaseNotes", ""))
		self.success({"message": "Version created successfully", "versionId": application["applicationId"] + "-" + version_name,
			"applicationId": application["applicationId"], "version": version_name, "fileSize": len(data),
			"checksum": checksum}, 201)

	def upload(self, store, body):
		content_type = self.headers.get("Content-Type", "")
		if not content_type.startswith("multipart/form-data"):
			return self.failure(400, "VALIDATION_ERROR", "multipart/form-data expected")
		message = email.parser.BytesParser(policy=email.policy.HTTP).parsebytes(
			b"Content-Type: " + content_type.encode() + b"\r\n\r\n" + body)
		fields = {}
		file_name = file_data = None
		for part in message.iter_parts():
			name = part.get_param("name", header="content-disposition")
			if name == "file":
				file_name = part.get_filename()
				file_data = part.get_payload(decode=True)
			else:
				fields[name] = part.get_content().strip()
		application = store.state["applications"].get(fields.get("applicationId", ""))
		if application is None or application.get("deleted"):
			return self.failure(404, "NOT_FOUND", "Application '%s' not found" % fields.get("applicationId"))
		version_name = fields.get("version", "")
		if not VERSION_PATTERN.match(version_name) or file_name is None:
			return self.failure(400, "VALIDATION_ERROR", "version and file required")
		file_type = fields.get("fileType", "MAIN")
		if file_type not in FILE_TYPES:
			return self.failure(400, "VALIDATION_ERROR", "fileType must be one of " + ", ".join(FILE_TYPES))
		version = application["versions"].setdefault(version_name, {"version": version_name, "createdAt": now(),
			"isEnabled": False, "releaseNotes": fields.get("releaseNotes", ""), "files": []})
		if any(item["fileName"] == file_name for item in version["files"]):
			return self.failure(409, "CONFLICT", "File '%s' already in version '%s'" % (file_name, version_name))
		file_id = str(uuid.uuid4())
		store.file_path(file_id).write_bytes(file_data)
		checksum = hashlib.sha256(file_data).hexdigest()
		version["files"].append({"fileId": file_id, "fileName": file_name, "fileType": file_type, "fileSize": len(file_data),
			"checksum": checksum, "order": len(version["files"]) + 1})
		application["updatedAt"] = now()
		store.save()
		self.success({"message": "Version created successfully", "versionId": application["applicationId"] + "-" + version_name,
			"applicationId": application["applicationId"], "version": version_name, "fileId": file_id,
			"fileSize": len(file_data), "checksum": checksum}, 201)


def main():
	parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
	parser.add_argument("--store", required=True, help="where it keeps what is uploaded")
	parser.add_argument("--host", default="127.0.0.1", help="QEMU's user network reaches 127.0.0.1 as 10.0.2.2")
	parser.add_argument("--port", type=int, default=8765)
	parser.add_argument("--style", choices=("docs", "server"), default="docs")
	parser.add_argument("--page-size", type=int, default=2, help="applications per page at most (to test paging)")
	parser.add_argument("--customer-key", default="mock.customer")
	parser.add_argument("--admin-key", default="mock.admin")
	parser.add_argument("--signature-check", type=float, default=0, metavar="SECONDS")
	parser.add_argument("--signature-fails", action="store_true")
	arguments = parser.parse_args()
	server = http.server.ThreadingHTTPServer((arguments.host, arguments.port), Handler)
	server.store = Store(arguments.store)
	server.style = arguments.style
	server.page_size = arguments.page_size
	server.customer_key = arguments.customer_key
	server.admin_key = arguments.admin_key
	server.signature_check = arguments.signature_check
	server.signature_fails = arguments.signature_fails
	server.checks = {}
	sys.stderr.write("mock: BinDist API on http://%s:%d/v1 (%s style)\n" % (arguments.host, arguments.port, arguments.style))
	server.serve_forever()


if __name__ == "__main__":
	main()
