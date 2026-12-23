// Host test of libbindist's pure parts (Src/user/libraries/bindist:
// responses.cpp, settings.cpp; tools/tests/run.sh): the answers as the
// documentation shows them (docs.bindist.eu/api/*.html) and as the
// open-source server makes them (bindist-terraform's functions/*/index.ts,
// responses.ts), and the settings file
#include "bindist/responses.h"
#include "bindist/settings.h"

#include <cstdio>
#include <string>

namespace {

int checks = 0;
int failed = 0;

void check(const bool ok, const char *what)
{
	++checks;
	if (!ok) {
		++failed;
		std::printf("FAILED: %s\n", what);
	}
}

constexpr const char *EMPTY_SHA = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";

// applications.html: the documented list, with a cursor
void test_documented_applications()
{
	const std::string documented = R"({
  "success": true,
  "data": {
    "applications": [
      {
        "applicationId": "my-app",
        "name": "My Application",
        "description": "A sample application for demonstration",
        "isActive": true,
        "tags": ["windows", "utility"],
        "createdAt": "2024-06-15T10:30:00Z",
        "updatedAt": "2025-01-10T14:22:00Z"
      }
    ],
    "pagination": { "hasMore": true, "nextCursor": "eyJsYXN0S2V5Ijp7" }
  }
})";
	const auto page = bindist::responses::applications(documented, 1);
	check(page.has_value(), "documented applications: parsed");
	if (!page) {
		return;
	}
	check(page->applications.size() == 1, "documented applications: one");
	const auto &application = page->applications.front();
	check(application.id == "my-app" && application.name == "My Application", "documented applications: id and name");
	check(application.tags.size() == 2 && application.tags[1] == "utility", "documented applications: tags");
	check(application.is_active && application.updated_at == "2025-01-10T14:22:00Z", "documented applications: flags, times");
	check(page->next_cursor == "eyJsYXN0S2V5Ijp7" && !page->next_page, "documented applications: the next cursor");

	const auto last = bindist::responses::applications(
		R"({"success":true,"data":{"applications":[],"pagination":{"hasMore":false,"nextCursor":null}}})", 3);
	check(last && last->applications.empty() && !last->next_cursor && !last->next_page, "documented applications: the last page");
}

// listApplications/index.ts + responses.ts: pages counted in meta
void test_server_applications()
{
	const std::string server = R"({"success":true,"data":{"applications":[
		{"applicationId":"zlib","name":"zlib","description":"compression","isActive":true,
		 "createdAt":"2026-12-01T00:00:00.000Z","updatedAt":"2026-12-02T00:00:00.000Z","tags":["qos-pkg","qos-1","x86_64"]},
		{"applicationId":"curl","name":"curl","isActive":false,"createdAt":"x","updatedAt":"y"}],
		"isAdmin":false,"isFinancialAdmin":false},
		"meta":{"requestId":"0b8c","version":"1.0.0","pagination":{"page":2,"limit":2,"total":5,"hasNext":true,"hasPrevious":true}}})";
	const auto page = bindist::responses::applications(server, 2);
	check(page && page->applications.size() == 2, "server applications: parsed");
	if (!page) {
		return;
	}
	check(page->next_page == 3u && !page->next_cursor, "server applications: the next page");
	check(page->applications[0].tags.size() == 3, "server applications: tags");
	check(!page->applications[1].is_active && page->applications[1].tags.empty() && page->applications[1].description.empty(),
		"server applications: no tags, no description");
	const auto last = bindist::responses::applications(R"({"success":true,"data":{"applications":[]},
		"meta":{"pagination":{"page":3,"limit":2,"total":5,"hasNext":false,"hasPrevious":true}}})", 3);
	check(last && !last->next_page, "server applications: the last page");
}

void test_application()
{
	const auto application = bindist::responses::application(R"({"success":true,"data":{"applicationId":"my-app",
		"name":"My Application","isActive":true,"tags":["windows","utility"],"versionCount":5}})");
	check(application && application->id == "my-app" && application->tags.size() == 2, "application");
	const auto without_id = bindist::responses::application(R"({"success":true,"data":{"name":"x"}})");
	check(!without_id && without_id.error().kind == bindist::ErrorKind::RESPONSE, "application: no id refused");
}

// versions.html, and listVersions/index.ts (isEnabled, no checksum)
void test_versions()
{
	const auto documented = bindist::responses::versions(R"({
  "success": true,
  "data": {
    "versions": [
      {
        "applicationId": "my-app",
        "version": "2.1.0",
        "versionId": "v-abc123",
        "isActive": true,
        "releaseNotes": "Bug fixes and performance improvements",
        "fileSize": 15728640,
        "checksum": "sha256:e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
        "downloadCount": 450,
        "createdAt": "2025-01-10T10:00:00Z"
      }
    ]
  }
})");
	check(documented && documented->size() == 1, "documented versions: parsed");
	if (documented && documented->size() == 1) {
		const auto &version = documented->front();
		check(version.version == "2.1.0" && version.id == "v-abc123" && version.file_size == 15728640
			&& version.download_count == 450, "documented versions: fields");
		check(version.sha256 == EMPTY_SHA, "documented versions: the checksum without its prefix");
		check(version.is_enabled, "documented versions: enabled when not said");
	}
	const auto server = bindist::responses::versions(R"({"success":true,"data":{"versions":[
		{"versionId":"zlib-1.3.1_qos-1_x86_64","applicationId":"zlib","version":"1.3.1_qos-1_x86_64","isActive":true,
		 "isEnabled":false,"createdAt":"a","updatedAt":"b","fileSize":6000000000,"downloadCount":0}]},"meta":{"requestId":"r","version":"1.0.0"}})");
	check(server && server->size() == 1 && !server->front().is_enabled, "server versions: disabled");
	check(server && server->front().file_size == 6000000000ULL, "server versions: a size above 4GB");
	check(server && server->front().sha256.empty(), "server versions: no checksum");
}

// versions.html's files, and listVersionFiles/index.ts (a plain hex checksum)
void test_files()
{
	const auto files = bindist::responses::files(R"({"success":true,"data":{"applicationId":"hello","version":"1",
		"files":[
		{"fileId":"f2","fileName":"manifest.json","fileType":"CONFIGURATION","fileSize":512,"checksum":"E3B0C44298FC1C149AFBF4C8996FB92427AE41E4649B934CA495991B7852B855","order":2},
		{"fileId":"f-main001","fileName":"my-app-2.1.0.exe","fileType":"MAIN","fileSize":15728640,"checksum":"sha256:e3b0c44298fc1c149afbf4c8996fb924","order":1},
		{"fileId":"f3","fileName":"README.md","fileType":"DOCUMENTATION","fileSize":10,"checksum":"","order":3,"description":"read me"},
		{"fileId":"f4","fileName":"odd","fileType":"SOMETHING","fileSize":1,"checksum":"md5:abc","order":4}]}})");
	check(files && files->size() == 4, "files: parsed");
	if (!files || files->size() != 4) {
		return;
	}
	check((*files)[0].id == "f-main001" && (*files)[1].id == "f2", "files: by their order");
	check((*files)[0].type == bindist::FileType::MAIN && (*files)[1].type == bindist::FileType::CONFIGURATION
		&& (*files)[2].type == bindist::FileType::DOCUMENTATION && (*files)[3].type == bindist::FileType::OTHER, "files: types");
	check((*files)[0].sha256.empty(), "files: a cut-short checksum (the documentation's example) is none");
	check((*files)[1].sha256 == EMPTY_SHA, "files: a plain checksum in capitals");
	check((*files)[3].sha256.empty(), "files: another algorithm is none");
	check((*files)[2].description == "read me", "files: description");
	const auto nameless = bindist::responses::files(R"({"success":true,"data":{"files":[{"fileId":"x"}]}})");
	check(!nameless, "files: one without a name refused");
}

// downloads.html (downloadUrl) and getDownloadUrl/index.ts (url)
void test_download_links()
{
	const auto documented = bindist::responses::download_link(R"({"success":true,"data":{
		"downloadUrl":"https://storage.bindist.eu/bindist-apps/x","expiresAt":"2025-01-15T12:30:00Z",
		"fileName":"my-app-2.1.0.exe","fileSize":15728640,"checksum":"sha256:e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"}})");
	check(documented && documented->url == "https://storage.bindist.eu/bindist-apps/x" && documented->file_size == 15728640
		&& documented->sha256 == EMPTY_SHA, "documented download link");
	const auto server = bindist::responses::download_link(R"({"success":true,"data":{"downloadId":"d1",
		"url":"https://s3/x?X-Amz-Signature=1","expiresAt":"t","fileName":"a.tar.gz","fileSize":3,"checksum":"e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"}})");
	check(server && server->url == "https://s3/x?X-Amz-Signature=1" && server->download_id == "d1"
		&& server->sha256 == EMPTY_SHA, "server download link");
	const auto no_url = bindist::responses::download_link(R"({"success":true,"data":{"fileName":"a"}})");
	check(!no_url, "download link without a URL refused");
	const auto share = bindist::responses::share_link(R"({"success":true,"data":{
		"shareUrl":"https://api.bindist.eu/v1/downloads/share/tok_abc123xyz","expiresAt":"2025-01-15T13:00:00Z","token":"tok_abc123xyz"}})");
	check(share && share->token == "tok_abc123xyz" && share->url.ends_with("/tok_abc123xyz"), "share link");
}

void test_errors()
{
	const auto refused = bindist::responses::versions(R"({"success":false,"error":{"code":"NOT_FOUND",
		"message":"Application 'x' not found","timestamp":"t"},"meta":{"requestId":"r","version":"1.0.0"}})");
	check(!refused && refused.error().kind == bindist::ErrorKind::SERVICE && refused.error().code == "NOT_FOUND"
		&& refused.error().message == "Application 'x' not found", "an error envelope");
	const auto service = bindist::responses::service_error(R"({"success":false,"error":{"code":"UNAUTHORIZED","message":"Missing or invalid API key"}})", 401);
	check(service.http_status == 401 && service.code == "UNAUTHORIZED", "service error");
	const auto gateway = bindist::responses::service_error("<html>Bad Gateway</html>", 502);
	check(gateway.http_status == 502 && gateway.code.empty() && gateway.message == "HTTP status 502", "service error: not JSON");
	const auto broken = bindist::responses::versions(R"({"success":true,"data":{"versions":[)");
	check(!broken && broken.error().kind == bindist::ErrorKind::RESPONSE, "broken JSON refused");
	const auto no_list = bindist::responses::versions(R"({"success":true,"data":{}})");
	check(!no_list, "no list refused");
	const auto array = bindist::responses::versions("[]");
	check(!array, "not an object refused");
}

void test_settings()
{
	const auto settings = bindist::parse_settings("# QOS's packages\n"
		"url  https://api.bindist.eu/v1/\n"
		"key\tt1.secret # read-only\n"
		"\n"
		"release qos-1\r\n"
		"arch x86_64\n"
		"ca /etc/ssl/cert.pem\n");
	check(settings.has_value(), "settings: parsed");
	if (settings) {
		check(settings->url == "https://api.bindist.eu/v1", "settings: url without its trailing /");
		check(settings->key == "t1.secret", "settings: key without its comment");
		check(settings->ca_file == "/etc/ssl/cert.pem" && settings->channel.empty(), "settings: ca, no channel");
		check(settings->value_of("release") == "qos-1" && settings->value_of("arch") == "x86_64"
			&& settings->value_of("other").empty(), "settings: other words");
	}
	check(!bindist::parse_settings("url http://x\n"), "settings: no key refused");
	check(!bindist::parse_settings("key k\n"), "settings: no url refused");
	const auto empty_value = bindist::parse_settings("url http://x\nkey\n");
	check(!empty_value && empty_value.error().message.starts_with("line 2"), "settings: a word without a value");
}

void test_checksums()
{
	check(bindist::responses::sha256_of(std::string{"sha256:"} + EMPTY_SHA) == EMPTY_SHA, "sha256: with prefix");
	check(bindist::responses::sha256_of("sha512:00").empty(), "sha256: another prefix");
	check(bindist::responses::sha256_of(std::string(63, 'a')).empty(), "sha256: too short");
	check(bindist::responses::sha256_of(std::string(64, 'g')).empty(), "sha256: not hex");
}

} // namespace

int main()
{
	test_documented_applications();
	test_server_applications();
	test_application();
	test_versions();
	test_files();
	test_download_links();
	test_errors();
	test_settings();
	test_checksums();
	std::printf("bindist: %d checks, %d failed\n", checks, failed);
	return failed;
}
