// Host-side tests for the PrintBridge services. Builds without LVGL.
//   g++ -std=c++17 -Isrc/platform tests/service_tests.cpp src/platform/{process,cups_client,print_controller,web_server,web_ui}.cpp -lpthread
// Run with PATH pointing at tests/fakebin first and PB_FAKE_STATE set (see run_tests.sh).

#include "cups_client.h"
#include "print_controller.h"
#include "process.h"
#include "web_server.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <thread>

using namespace pb;
namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ << "  " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)

static std::string sh(const std::string& cmd) {
    auto r = run_process({"sh", "-c", cmd}, {}, 60000);
    return r.output;
}

static std::string read_file(const std::string& path) {
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static void wait_for(const std::function<bool()>& pred, int ms = 8000) {
    for (int i = 0; i < ms / 50 && !pred(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

static void test_parsers() {
    const std::string lpq =
        "Canon_L100 is ready and printing\n"
        "Rank    Owner   Job     File(s)                         Total Size\n"
        "active  pi      12      report.pdf                      10240 bytes\n"
        "1st     anonymous 13    My Photo 2.jpg                  2048 bytes\n";
    auto jobs = parse_lpq(lpq);
    CHECK(jobs.size() == 2);
    CHECK(jobs[0].id == 12 && jobs[0].rank == "active" && jobs[0].title == "report.pdf");
    CHECK(jobs[1].title == "My Photo 2.jpg" && jobs[1].owner == "anonymous" && jobs[1].size_bytes == 2048);
    CHECK(parse_lpq("Canon_L100 is ready\nno entries\n").empty());

    QueueStatus st;
    CHECK(parse_lpstat_printer("printer Canon_L100 is idle.  enabled since X\n\tWaiting for printer.\n", st));
    CHECK(st.state == PrinterState::Idle && st.reason == "Waiting for printer.");
    QueueStatus st2;
    CHECK(parse_lpstat_printer("printer Q disabled since Fri -\n\tPaused\n", st2));
    CHECK(st2.state == PrinterState::Stopped && st2.reason == "Paused");
    QueueStatus st3;
    CHECK(parse_lpstat_printer("printer Q now printing Q-7.  enabled since\n", st3));
    CHECK(st3.state == PrinterState::Printing);
    QueueStatus st4;
    CHECK(!parse_lpstat_printer("lpstat: Invalid destination name in list \"Q\".\n", st4));

    CHECK(parse_lp_job_id("request id is Canon_L100-14 (1 file(s))\n") == 14);
    CHECK(parse_lp_job_id("lp: Error - no default destination available.") == 0);
    CHECK(parse_lpoptions_shared("a=1 printer-is-shared=true b=2"));
    CHECK(!parse_lpoptions_shared("printer-is-shared=false"));

    CHECK(pick_usb_uri("network http\ndirect usb://HP/LaserJet\ndirect usb://Canon/MF4400?serial=1\n"
                       "direct usb://Canon/L100?serial=2\n",
                       {"L100", "L170"}) == "usb://Canon/L100?serial=2");
    CHECK(pick_usb_uri("direct usb://Canon/Other?serial=1\n", {"L100"}) == "usb://Canon/Other?serial=1");
    // Real CardputerZero + FAXPHONE L100 output: fax side listed first must be skipped.
    const std::string l100 =
        "direct cnusbufr2:/dev/usb/lp0\n"
        "direct cnusbufr2:/dev/usb/lp1\n"
        "direct usb://Canon/L100/L150/L170%20FAX?serial=01692001F203\n"
        "direct usb://Canon/L100/L150/L170?serial=01692001F203&interface=1\n";
    CHECK(pick_usb_uri(l100, {"L100", "L170", "L150"}) ==
          "usb://Canon/L100/L150/L170?serial=01692001F203&interface=1");
    CHECK(pick_usb_uri("direct usb://Canon/L100%20FAX?serial=1\n", {"L100"}).empty());
    // "FAXPHONE" in a model name is not the fax interface.
    CHECK(pick_usb_uri("direct usb://Canon/FAXPHONE%20L100?serial=1\n", {"L100"}) ==
          "usb://Canon/FAXPHONE%20L100?serial=1");
    CHECK(pick_usb_uri("direct usb://HP/X\n", {"L100"}).empty());

    CHECK(valid_page_ranges(""));
    CHECK(valid_page_ranges("1"));
    CHECK(valid_page_ranges("1-3,5,7-"));
    CHECK(!valid_page_ranges("1,"));
    CHECK(!valid_page_ranges("a-b"));
    CHECK(!valid_page_ranges("-3"));
    CHECK(!valid_page_ranges("1;rm"));

    CHECK(url_decode("a%20b+c%2F") == "a b c/");
    auto q = parse_query("name=My%20File.pdf&copies=2&x");
    CHECK(q["name"] == "My File.pdf" && q["copies"] == "2" && q.count("x"));
    CHECK(json_escape("a\"b\\c\n<") == "a\\\"b\\\\c\\n\\u003c");
    CHECK(sanitize_filename("../../etc/passwd") == "passwd");
    CHECK(sanitize_filename("-rf .pdf") == "rf .pdf");
    CHECK(sanitize_filename("photo$(x).jpg") == "photo__x_.jpg");
    CHECK(sanitize_filename("") == "upload");
    CHECK(is_lan_ipv4(0xC0A80105));   // 192.168.1.5
    CHECK(is_lan_ipv4(0x0A000001));   // 10.0.0.1
    CHECK(is_lan_ipv4(0x7F000001));   // 127.0.0.1
    CHECK(!is_lan_ipv4(0x08080808));  // 8.8.8.8
    CHECK(!is_lan_ipv4(0xAC200001));  // 172.32.0.1
    CHECK(allowed_print_extension("a.PDF") && allowed_print_extension("b.jpeg"));
    CHECK(!allowed_print_extension("c.docx") && !allowed_print_extension("noext"));

    auto r = run_process({"sh", "-c", "read x; echo got:$x; echo err >&2; exit 3"}, "hello\n");
    CHECK(r.exit_code == 3 && r.output.find("got:hello") != std::string::npos &&
          r.output.find("err") != std::string::npos);
    auto t = run_process({"sleep", "5"}, {}, 300);
    CHECK(t.timed_out && t.exit_code == -1);
    auto missing = run_process({"definitely-not-a-program-xyz"});
    CHECK(missing.exit_code == 127);
    CHECK(generate_pin(6).size() == 6);
    std::cout << "parsers ok\n";
}

static void test_controller_and_web(const std::string& state) {
    BridgeConfig cfg;
    cfg.data_dir = state + "/data";
    cfg.web_port = 18631;
    cfg.poll_interval_ms = 200;
    cfg.extra_ppd_dirs = {state + "/ppd"};
    PrintController controller(cfg);
    controller.start();
    wait_for([&] { return controller.snapshot().version > 2; });

    auto snap = controller.snapshot();
    CHECK(snap.web_running);
    CHECK(snap.pin.size() == 6);
    CHECK(snap.queue.state == PrinterState::NotConfigured);
    CHECK(!snap.setup.complete());
    CHECK(snap.setup.ppd.empty());

    const std::string base = "http://127.0.0.1:18631";
    const std::string jar = state + "/cookies";
    const std::string curl = "curl -s -o /dev/stderr -w '%{http_code}' ";

    // A TLS ClientHello (browser trying https:// first) is dropped at once, not after 30 s.
    {
        const auto t0 = std::chrono::steady_clock::now();
        sh("python3 -c \"import socket;s=socket.create_connection(('127.0.0.1',18631));"
           "s.sendall(bytes([22,3,1,0,5])+b'hello');s.settimeout(10);s.recv(100)\" >/dev/null 2>&1");
        const auto secs = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - t0).count();
        CHECK(secs < 5);
    }
    // Page loads without auth; API does not.
    CHECK(sh(curl + base + "/ 2>/dev/null") == "200");
    CHECK(sh(curl + base + "/api/status 2>/dev/null") == "401");
    // Login needs the CSRF header, rejects wrong PIN.
    CHECK(sh(curl + "-X POST -d pin=" + snap.pin + " " + base + "/api/login 2>/dev/null") == "403");
    CHECK(sh(curl + "-H 'X-PB: 1' -d pin=000000x " + base + "/api/login 2>/dev/null") == "401");
    CHECK(sh(curl + "-c " + jar + " -H 'X-PB: 1' -d pin=" + snap.pin + " " + base + "/api/login 2>/dev/null") == "200");
    const std::string auth = "-b " + jar + " -H 'X-PB: 1' ";
    const auto status = sh("curl -s " + auth + base + "/api/status");
    CHECK(status.find("\"state\":\"Not set up\"") != std::string::npos);
    CHECK(status.find("\"complete\":false") != std::string::npos);

    // Driver upload validation.
    sh("head -c 2048 /dev/urandom > " + state + "/linux-UFRII-drv-v640-m17n-10.tar.gz");
    CHECK(sh(curl + auth + "--data-binary @" + state + "/linux-UFRII-drv-v640-m17n-10.tar.gz '" + base +
             "/api/driver?name=evil.sh' 2>/dev/null") == "415");
    // Build a fake Canon tarball holding an arm64 deb.
    sh("mkdir -p " + state + "/tb/linux-UFRII-drv-v640-m17n/ARM64/Debian && echo deb > " + state +
       "/tb/linux-UFRII-drv-v640-m17n/ARM64/Debian/cnrdrvcups-ufr2-uk_6.40-1.10_arm64.deb && echo x > " + state +
       "/tb/linux-UFRII-drv-v640-m17n/x64/Debian/skip_amd64.deb 2>/dev/null; tar -czf " + state +
       "/drv.tar.gz -C " + state + "/tb .");
    CHECK(sh(curl + auth + "--data-binary @" + state + "/drv.tar.gz '" + base +
             "/api/driver?name=linux-UFRII-drv-v640-m17n-10.tar.gz' 2>/dev/null") == "200");
    wait_for([&] { return !controller.snapshot().setup.driver_upload.empty(); });
    CHECK(!controller.snapshot().setup.driver_upload.empty());

    // Setup with wrong password fails cleanly.
    controller.run_setup_async("wrong");
    wait_for([&] { auto s = controller.snapshot(); return !s.setup_running && !s.setup_log.empty(); });
    snap = controller.snapshot();
    CHECK(!snap.setup_log.empty() && snap.setup_log.back() == "Password rejected");
    CHECK(snap.last_event.error);

    // Correct password: installs driver from tarball, creates queue, shares it.
    controller.run_setup_async("secret");
    wait_for([&] { auto s = controller.snapshot(); return !s.setup_running && s.setup.complete(); }, 15000);
    snap = controller.snapshot();
    for (const auto& l : snap.setup_log) std::cout << "  setup: " << l << "\n";
    CHECK(snap.setup.complete());
    CHECK(snap.last_event.text == "Setup complete");
    const auto apt = read_file(state + "/apt_calls");
    CHECK(apt.find("cnrdrvcups-ufr2-uk_6.40-1.10_arm64.deb") != std::string::npos);
    const auto lpadmin = read_file(state + "/lpadmin_calls");
    CHECK(lpadmin.find("-p Canon_L100 -E") != std::string::npos);
    CHECK(lpadmin.find("-v usb://Canon/L100?serial=ABC123") != std::string::npos);
    CHECK(lpadmin.find("CNRCUPSL170ZK.ppd") != std::string::npos);
    CHECK(lpadmin.find("printer-is-shared=true") != std::string::npos);
    CHECK(read_file(state + "/sudo_calls").find("cupsctl --share-printers") != std::string::npos);
    CHECK(snap.queue.state == PrinterState::Idle);
    CHECK(snap.queue.shared);

    // Print a PDF over the web: options become lp args, spool file is removed.
    sh("printf '%%PDF-1.4 test' > " + state + "/doc.pdf");
    const auto print = sh("curl -s " + auth + "--data-binary @" + state + "/doc.pdf '" + base +
                          "/api/print?name=My%20Doc.pdf&copies=3&pages=1-2&fit=1'");
    CHECK(print.find("\"ok\":true,\"job\":42") != std::string::npos);
    const auto lp_calls = read_file(state + "/lp_calls");
    CHECK(lp_calls.find("-d Canon_L100 -n 3 -t My Doc.pdf -o fit-to-page -P 1-2 --") != std::string::npos);
    CHECK(read_file(state + "/last_printed") == "%PDF-1.4 test");
    std::error_code ec;
    CHECK(fs::is_empty(controller.spool_dir(), ec));
    // Bad inputs.
    CHECK(sh(curl + auth + "--data-binary @" + state + "/doc.pdf '" + base + "/api/print?name=x.docx' 2>/dev/null") == "415");
    CHECK(sh(curl + auth + "--data-binary @" + state + "/doc.pdf '" + base + "/api/print?name=x.pdf&pages=1;id' 2>/dev/null") == "400");
    CHECK(sh(curl + "-b " + jar + " --data-binary @" + state + "/doc.pdf '" + base + "/api/print?name=x.pdf' 2>/dev/null") == "403");

    // Note printing.
    const auto note = sh("curl -s " + auth + "-H 'Content-Type: text/plain' --data-binary 'hello printer' '" + base + "/api/text'");
    CHECK(note.find("\"ok\":true") != std::string::npos);
    CHECK(read_file(state + "/last_printed") == "hello printer\n");
    CHECK(read_file(state + "/lp_calls").find("-t Note -o cpi=12") != std::string::npos);

    // Queue shows jobs; cancel works; cancelling someone else's job reports clearly.
    controller.request_refresh();
    wait_for([&] { return !controller.snapshot().queue.jobs.empty(); });
    CHECK(!controller.snapshot().queue.jobs.empty());
    CHECK(sh("curl -s " + auth + "-X POST '" + base + "/api/cancel?id=43'").find("\"ok\":true") != std::string::npos);
    CHECK(sh("curl -s " + auth + "-X POST '" + base + "/api/cancel?id=999'").find("another user") != std::string::npos);

    // UI-side async print of a local file.
    controller.print_file_async(state + "/doc.pdf", PrintOptions{2, false, "", ""});
    wait_for([&] { return controller.snapshot().last_event.text.find("doc.pdf: job") != std::string::npos; });
    CHECK(controller.snapshot().last_event.text.find("doc.pdf: job") != std::string::npos);
    CHECK(fs::exists(state + "/doc.pdf"));  // local files are never deleted

    // Brute-force lockout after 5 bad PINs.
    for (int i = 0; i < 5; ++i) sh("curl -s -H 'X-PB: 1' -d pin=1 " + base + "/api/login");
    CHECK(sh(curl + "-H 'X-PB: 1' -d pin=" + snap.pin + " " + base + "/api/login 2>/dev/null") == "429");

    controller.stop();
    std::cout << "controller + web ok\n";
}

int main() {
    const char* state = std::getenv("PB_FAKE_STATE");
    test_parsers();
    if (state) {
        test_controller_and_web(state);
    }
    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "ALL TESTS PASSED\n";
    return 0;
}
