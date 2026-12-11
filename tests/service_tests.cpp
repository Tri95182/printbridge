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

    // lpstat -v / -d
    auto queues = parse_lpstat_devices("device for Canon_L100: usb://Canon/L100?serial=1\n"
                                       "device for Brother_HL-2240_series: usb://Brother/HL-2240%20series?serial=B\n");
    CHECK(queues.size() == 2 && queues[1].name == "Brother_HL-2240_series" &&
          queues[1].uri == "usb://Brother/HL-2240%20series?serial=B");
    CHECK(parse_lpstat_default("system default destination: Canon_L100\n") == "Canon_L100");
    CHECK(parse_lpstat_default("no system default destination\n").empty());

    // IEEE 1284 device IDs
    const std::string brother_id = "MFG:Brother;CMD:PJL,HBP;MDL:HL-2240 series;CLS:PRINTER;CID:Brother Laser Type1;";
    CHECK(device_id_field(brother_id, "MDL") == "HL-2240 series");
    CHECK(device_id_field(brother_id, "mfg") == "Brother");
    CHECK(device_id_field("MANUFACTURER:HP;MODEL:LaserJet 1020;", "MDL") == "LaserJet 1020");
    CHECK(device_id_field(brother_id, "DES").empty());

    // Real CardputerZero + FAXPHONE L100 lpinfo output: fax side listed first must be skipped.
    const std::string lpinfo_v =
        "Device: uri = cnusbufr2:/dev/usb/lp0\n        class = direct\n        info = Canon\n"
        "Device: uri = usb://Canon/L100/L150/L170%20FAX?serial=01692001F203\n        class = direct\n"
        "        make-and-model = Canon L100/L150/L170 FAX\n"
        "        device-id = MFG:Canon;MDL:L100/L150/L170 FAX;CMD:FAX;\n"
        "Device: uri = usb://Canon/L100/L150/L170?serial=01692001F203&interface=1\n        class = direct\n"
        "        make-and-model = Canon L100/L150/L170\n        device-id = MFG:Canon;MDL:L100/L150/L170;CMD:UFR2;\n"
        "Device: uri = usb://Brother/HL-2240%20series?serial=E1N123456\n        class = direct\n"
        "        make-and-model = Brother HL-2240 series\n        device-id = " + brother_id + "\n";
    const auto devices = parse_lpinfo_devices(lpinfo_v);
    CHECK(devices.size() == 4);
    CHECK(devices[2].device_id == "MFG:Canon;MDL:L100/L150/L170;CMD:UFR2;");
    UsbPrinter canon;
    canon.vendor_id = "04a9";
    canon.serial = "01692001F203";
    canon.device_id = "MFG:Canon;MDL:L100/L150/L170;CMD:UFR2;";
    UsbPrinter brother;
    brother.vendor_id = "04f9";
    brother.serial = "E1N123456";
    brother.device_id = brother_id;
    CHECK(pick_device_uri(devices, canon) == "usb://Canon/L100/L150/L170?serial=01692001F203&interface=1");
    CHECK(pick_device_uri(devices, brother) == "usb://Brother/HL-2240%20series?serial=E1N123456");
    CHECK(is_fax_interface("usb://Canon/L100/L150/L170%20FAX?serial=1"));
    CHECK(!is_fax_interface("usb://Canon/FAXPHONE%20L100?serial=1"));  // FAXPHONE is a model name
    CHECK(uri_matches_printer("usb://Canon/L100/L150/L170%20FAX?serial=01692001F203", canon));
    CHECK(!uri_matches_printer("usb://Brother/HL-2240%20series?serial=E1N123456", canon));
    CHECK(usb_uri_serial("usb://A/B?serial=X%2FY&interface=1") == "X/Y");
    UsbPrinter no_serial;  // printers without a USB serial match by model
    no_serial.vendor_id = "03f0";
    no_serial.device_id = "MFG:Hewlett-Packard;MDL:HP LaserJet 1020;";
    CHECK(pick_device_uri(parse_lpinfo_devices("Device: uri = usb://HP/LaserJet%201020\n"), no_serial) ==
          "usb://HP/LaserJet%201020");  // only HP device: used even though names differ
    CHECK(canon.display_name() == "Canon L100/L150/L170");
    CHECK(no_serial.display_name() == "HP LaserJet 1020");
    UsbPrinter bare;  // no device ID: fall back to USB strings / vendor table
    bare.vendor_id = "04b8";
    bare.product = "ET-2720 Series";
    CHECK(bare.display_name() == "Epson ET-2720 Series");

    // Driver ranking on a realistic `lpinfo -l -m` list.
    const std::string lpinfo_m =
        "Model:  name = drv:///brlaser.drv/br2240d.ppd\n        natural_language = en\n"
        "        make-and-model = Brother HL-2240D series, using brlaser v6\n"
        "        device-id = MFG:Brother;CMD:PJL,HBP;MDL:HL-2240D series;CLS:PRINTER;\n"
        "Model:  name = drv:///brlaser.drv/br2250dn.ppd\n        make-and-model = Brother HL-2250DN series, using brlaser v6\n"
        "Model:  name = foomatic:Brother-HL-2240-hl1250.ppd\n        make-and-model = Brother HL-2240 Foomatic/hl1250\n"
        "Model:  name = CNRCUPSL170ZK.ppd\n        make-and-model = Canon L170/L150/L100 UFRII LT\n"
        "Model:  name = CNRCUPSFAXL170ZK.ppd\n        make-and-model = Canon L170/L150/L100 FAX\n"
        "Model:  name = drv:///hpcups.drv/hp-laserjet_1020.ppd\n        make-and-model = HP LaserJet 1020, hpcups 3.25.2\n"
        "        device-id = MFG:HP;MDL:hp LaserJet 1020;\n"
        "Model:  name = drv:///hpcups.drv/hp-laserjet_1022.ppd\n        make-and-model = HP LaserJet 1022, hpcups 3.25.2\n"
        "Model:  name = drv:///sample.drv/generic.ppd\n        make-and-model = Generic PostScript Printer\n"
        "Model:  name = drv:///sample.drv/generpcl.ppd\n        make-and-model = Generic PCL Laser Printer\n";
    const auto models = parse_lpinfo_models(lpinfo_m);
    CHECK(models.size() == 9);
    auto ranked = rank_drivers(models, "Brother", "HL-2240 series", brother_id);
    CHECK(!ranked.empty() && ranked[0].name == "drv:///brlaser.drv/br2240d.ppd");
    CHECK(std::none_of(ranked.begin(), ranked.end(), [](const DriverCandidate& c) { return c.name.find("generic") != std::string::npos; }));
    ranked = rank_drivers(models, "Canon", "L100/L150/L170", canon.device_id);
    CHECK(ranked.size() == 1 && ranked[0].name == "CNRCUPSL170ZK.ppd");  // never the FAX PPD
    ranked = rank_drivers(models, "Hewlett-Packard", "HP LaserJet 1020", "MFG:Hewlett-Packard;MDL:HP LaserJet 1020;");
    CHECK(!ranked.empty() && ranked[0].name == "drv:///hpcups.drv/hp-laserjet_1020.ppd");
    ranked = rank_drivers(models, "Kyocera", "FS-1020D", "MFG:Kyocera;MDL:FS-1020D;CMD:PCL5E,PJL,POSTSCRIPT;");
    CHECK(ranked.size() == 2 && ranked[0].name == "drv:///sample.drv/generic.ppd");  // generic PS, then PCL
    CHECK(rank_drivers(models, "Epson", "ET-2720", "MFG:EPSON;MDL:ET-2720;CMD:ESCPL2;").empty());
    CHECK(rank_drivers(models, "Canon", "L1000", "").empty());  // "L100" must not match "L1000"

    CHECK(make_queue_name("Brother", "HL-2240 series", {}) == "Brother_HL-2240_series");
    CHECK(make_queue_name("HP", "HP LaserJet 1020", {"HP_LaserJet_1020"}) == "HP_LaserJet_1020_2");
    CHECK(make_queue_name("Canon", "L100/L150/L170", {}) == "Canon_L100");
    CHECK(make_queue_name("Hewlett-Packard", "HP LaserJet 1020", {}) == "HP_LaserJet_1020");
    CHECK(!driver_hint_for_vendor("04a9").empty());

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

static void write_file(const std::string& path, const std::string& content) {
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream(path) << content;
}

// Fake world: a Canon FAXPHONE L100 (printer + fax interface) and a Brother HL-2240 on USB.
// The Canon already has a queue from v0.1.0 that points at the fax interface.
static void build_world(const std::string& state, const std::string& usb_root) {
    const std::string canon_id = "MFG:Canon;MDL:L100/L150/L170;CMD:UFR2;";
    const std::string brother_id = "MFG:Brother;CMD:PJL,HBP;MDL:HL-2240 series;CLS:PRINTER;";
    write_file(usb_root + "/1-1.2/idVendor", "04a9\n");
    write_file(usb_root + "/1-1.2/idProduct", "2765\n");
    write_file(usb_root + "/1-1.2/manufacturer", "Canon\n");
    write_file(usb_root + "/1-1.2/product", "L100/L150/L170\n");
    write_file(usb_root + "/1-1.2/serial", "01692001F203\n");
    write_file(usb_root + "/1-1.2/1-1.2:1.0/bInterfaceClass", "07\n");
    write_file(usb_root + "/1-1.2/1-1.2:1.0/ieee1284_id", "MFG:Canon;MDL:L100/L150/L170 FAX;CMD:FAX;\n");
    write_file(usb_root + "/1-1.2/1-1.2:1.1/bInterfaceClass", "07\n");
    write_file(usb_root + "/1-1.2/1-1.2:1.1/ieee1284_id", canon_id + "\n");
    write_file(usb_root + "/1-1.3/idVendor", "04f9\n");
    write_file(usb_root + "/1-1.3/idProduct", "002d\n");
    write_file(usb_root + "/1-1.3/product", "HL-2240 series\n");
    write_file(usb_root + "/1-1.3/serial", "E1N123456\n");
    write_file(usb_root + "/1-1.3/1-1.3:1.0/bInterfaceClass", "07\n");
    write_file(usb_root + "/1-1.3/1-1.3:1.0/ieee1284_id", brother_id + "\n");
    write_file(usb_root + "/1-1.4/idVendor", "046d\n");  // a keyboard: not a printer
    write_file(usb_root + "/1-1.4/1-1.4:1.0/bInterfaceClass", "03\n");

    write_file(state + "/devices",
               "Device: uri = usb://Canon/L100/L150/L170%20FAX?serial=01692001F203\n        class = direct\n"
               "        device-id = MFG:Canon;MDL:L100/L150/L170 FAX;\n"
               "Device: uri = usb://Canon/L100/L150/L170?serial=01692001F203&interface=1\n        class = direct\n"
               "        device-id = " + canon_id + "\n"
               "Device: uri = usb://Brother/HL-2240%20series?serial=E1N123456\n        class = direct\n"
               "        device-id = " + brother_id + "\n");
    write_file(state + "/models",
               "Model:  name = drv:///brlaser.drv/br2240d.ppd\n        make-and-model = Brother HL-2240D series, using brlaser v6\n"
               "Model:  name = drv:///brlaser.drv/br2250dn.ppd\n        make-and-model = Brother HL-2250DN series, using brlaser v6\n"
               "Model:  name = drv:///sample.drv/generic.ppd\n        make-and-model = Generic PostScript Printer\n");
    write_file(state + "/queues/Canon_L100/uri", "usb://Canon/L100/L150/L170%20FAX?serial=01692001F203\n");
    write_file(state + "/default", "Canon_L100\n");
}

static void test_controller_and_web(const std::string& state) {
    const std::string usb_root = state + "/usb";
    build_world(state, usb_root);
    setenv("PB_TEST_USB_ROOT", usb_root.c_str(), 1);

    BridgeConfig cfg;
    cfg.data_dir = state + "/data";
    cfg.config_dir = state + "/config";
    cfg.web_port = 18631;
    cfg.poll_interval_ms = 200;
    PrintController controller(cfg);
    controller.start();
    wait_for([&] { return controller.snapshot().version > 2 && controller.snapshot().setup.detected.size() == 2; });

    auto snap = controller.snapshot();
    CHECK(snap.web_running);
    CHECK(snap.pin.size() == 6);
    CHECK(snap.printers.size() == 1 && snap.printers[0].queue == "Canon_L100");
    CHECK(snap.default_queue == "Canon_L100");
    CHECK(snap.setup.detected.size() == 2);  // the keyboard is ignored
    CHECK(snap.setup.pending() == 2);         // Brother new, Canon on the fax interface
    CHECK(!snap.setup.complete());
    std::string brother_key;
    for (const auto& d : snap.setup.detected) {
        if (d.usb.vendor_id == "04f9") {
            brother_key = d.usb.key;
            CHECK(d.queue.empty());
            CHECK(d.usb.display_name() == "Brother HL-2240 series");
        }
        else {
            CHECK(d.queue == "Canon_L100" && d.choice_pending);
            CHECK(d.usb.model() == "L100/L150/L170");  // printer interface ID, not the fax one
        }
    }
    CHECK(brother_key == "04f9:002d:E1N123456");

    // A TLS ClientHello (browser trying https:// first) is dropped at once, not after 30 s.
    {
        const auto t0 = std::chrono::steady_clock::now();
        sh("python3 -c \"import socket;s=socket.create_connection(('127.0.0.1',18631));"
           "s.sendall(bytes([22,3,1,0,5])+b'hello');s.settimeout(10);s.recv(100)\" >/dev/null 2>&1");
        const auto secs = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - t0).count();
        CHECK(secs < 5);
    }

    const std::string base = "http://127.0.0.1:18631";
    const std::string jar = state + "/cookies";
    const std::string curl = "curl -s -o /dev/stderr -w '%{http_code}' ";

    CHECK(sh(curl + base + "/ 2>/dev/null") == "200");
    CHECK(sh(curl + base + "/api/status 2>/dev/null") == "401");
    CHECK(sh(curl + "-X POST -d pin=" + snap.pin + " " + base + "/api/login 2>/dev/null") == "403");
    CHECK(sh(curl + "-H 'X-PB: 1' -d pin=000000x " + base + "/api/login 2>/dev/null") == "401");
    CHECK(sh(curl + "-c " + jar + " -H 'X-PB: 1' -d pin=" + snap.pin + " " + base + "/api/login 2>/dev/null") == "200");
    const std::string auth = "-b " + jar + " -H 'X-PB: 1' ";
    const auto status = sh("curl -s " + auth + base + "/api/status");
    CHECK(status.find("\"queue\":\"Canon_L100\"") != std::string::npos);
    CHECK(status.find("\"name\":\"Brother HL-2240 series\"") != std::string::npos);
    CHECK(status.find("\"pending\":2") != std::string::npos);
    CHECK(status.find("\"complete\":false") != std::string::npos);

    // Drivers offered for the Brother, best first; choosing one validates the name.
    const auto drivers = sh("curl -s " + auth + "'" + base + "/api/drivers?key=" + brother_key + "'");
    CHECK(drivers.find("\"drivers\":[{\"name\":\"drv:///brlaser.drv/br2240d.ppd\"") != std::string::npos);
    CHECK(sh(curl + auth + "-X POST '" + base + "/api/driver-choice?key=" + brother_key +
             "&model=evil%3Bdriver' 2>/dev/null") == "400");

    // Driver upload: any .deb / .tar.gz package; other files refused.
    sh("head -c 2048 /dev/urandom > " + state + "/x.bin");
    CHECK(sh(curl + auth + "--data-binary @" + state + "/x.bin '" + base +
             "/api/driver?name=evil.sh' 2>/dev/null") == "415");
    sh("mkdir -p " + state + "/tb/linux-UFRII-drv-v640-m17n/ARM64/Debian && echo deb > " + state +
       "/tb/linux-UFRII-drv-v640-m17n/ARM64/Debian/cnrdrvcups-ufr2-uk_6.40-1.10_arm64.deb && echo deb > " + state +
       "/tb/linux-UFRII-drv-v640-m17n/ARM64/Debian/cnrdrvcups-ufr2-us_6.40-1.10_arm64.deb && tar -czf " + state +
       "/drv.tar.gz -C " + state + "/tb .");
    CHECK(sh(curl + auth + "--data-binary @" + state + "/drv.tar.gz '" + base +
             "/api/driver?name=linux-UFRII-drv-v640-m17n-10.tar.gz' 2>/dev/null") == "200");
    wait_for([&] { return !controller.snapshot().setup.driver_upload.empty(); });
    CHECK(!controller.snapshot().setup.driver_upload.empty());

    // Wrong password: nothing changes.
    controller.run_setup_async("wrong");
    wait_for([&] { auto s = controller.snapshot(); return !s.setup_running && !s.setup_log.empty(); });
    snap = controller.snapshot();
    CHECK(!snap.setup_log.empty() && snap.setup_log.back() == "Password rejected");
    CHECK(snap.last_event.error);

    // Right password: installs one Canon package, moves Canon_L100 off the fax interface,
    // adds the Brother with brlaser, shares both.
    controller.run_setup_async("secret");
    wait_for([&] { auto s = controller.snapshot(); return !s.setup_running && s.setup.complete(); }, 15000);
    snap = controller.snapshot();
    for (const auto& l : snap.setup_log) std::cout << "  setup: " << l << "\n";
    CHECK(snap.setup.complete());
    CHECK(snap.printers.size() == 2);
    const auto apt = read_file(state + "/apt_calls");
    CHECK(apt.find("cnrdrvcups-ufr2-uk_6.40-1.10_arm64.deb") != std::string::npos);
    CHECK(apt.find("-us_") == std::string::npos);  // one Canon region package only
    CHECK(read_file(state + "/queues/Canon_L100/uri") ==
          "usb://Canon/L100/L150/L170?serial=01692001F203&interface=1\n");
    CHECK(read_file(state + "/queues/Brother_HL-2240_series/uri") == "usb://Brother/HL-2240%20series?serial=E1N123456\n");
    CHECK(read_file(state + "/queues/Brother_HL-2240_series/model") == "drv:///brlaser.drv/br2240d.ppd\n");
    CHECK(fs::exists(state + "/queues/Brother_HL-2240_series/shared"));
    CHECK(fs::exists(state + "/queues/Canon_L100/shared"));
    CHECK(read_file(state + "/default") == "Canon_L100\n");  // existing default kept
    CHECK(read_file(state + "/sudo_calls").find("cupsctl --share-printers") != std::string::npos);
    CHECK(snap.setup.driver_upload.empty());  // package removed after install
    CHECK(snap.last_event.text == "Setup complete: 1 printer(s) added");

    // Running Setup again changes nothing.
    const auto lpadmin_before = read_file(state + "/lpadmin_calls");
    controller.run_setup_async("secret");
    wait_for([&] { auto s = controller.snapshot(); return !s.setup_running && s.last_event.text == "Setup complete"; });
    CHECK(read_file(state + "/lpadmin_calls").find("-E -v") == lpadmin_before.find("-E -v"));
    CHECK(controller.snapshot().printers.size() == 2);

    // Pick another driver for the Brother on the web page, then apply it with Setup.
    CHECK(sh("curl -s " + auth + "-X POST '" + base + "/api/driver-choice?key=" + brother_key +
             "&model=drv%3A%2F%2F%2Fbrlaser.drv%2Fbr2250dn.ppd'").find("\"ok\":true") != std::string::npos);
    wait_for([&] { return controller.snapshot().setup.pending() == 1; });
    CHECK(controller.snapshot().setup.pending() == 1);
    CHECK(read_file(state + "/config/drivers.conf").find("br2250dn.ppd") != std::string::npos);
    controller.run_setup_async("secret");
    wait_for([&] { auto s = controller.snapshot(); return !s.setup_running && s.setup.complete(); }, 15000);
    CHECK(read_file(state + "/queues/Brother_HL-2240_series/model") == "drv:///brlaser.drv/br2250dn.ppd\n");
    CHECK(controller.snapshot().setup.pending() == 0);

    // Print to a chosen printer, and to the default when none is given.
    sh("printf '%%PDF-1.4 test' > " + state + "/doc.pdf");
    auto print = sh("curl -s " + auth + "--data-binary @" + state + "/doc.pdf '" + base +
                    "/api/print?name=My%20Doc.pdf&printer=Brother_HL-2240_series&copies=3&pages=1-2&fit=1'");
    CHECK(print.find("\"ok\":true") != std::string::npos);
    auto lp_calls = read_file(state + "/lp_calls");
    CHECK(lp_calls.find("-d Brother_HL-2240_series -n 3 -t My Doc.pdf -o fit-to-page -P 1-2 --") != std::string::npos);
    CHECK(read_file(state + "/last_printed") == "%PDF-1.4 test");
    std::error_code ec;
    CHECK(fs::is_empty(controller.spool_dir(), ec));
    print = sh("curl -s " + auth + "--data-binary @" + state + "/doc.pdf '" + base + "/api/print?name=a.pdf'");
    CHECK(print.find("\"ok\":true") != std::string::npos);
    CHECK(read_file(state + "/lp_calls").find("-d Canon_L100 -n 1 -t a.pdf") != std::string::npos);
    CHECK(sh(curl + auth + "--data-binary @" + state + "/doc.pdf '" + base +
             "/api/print?name=x.pdf&printer=Nope' 2>/dev/null") == "400");
    CHECK(sh(curl + auth + "--data-binary @" + state + "/doc.pdf '" + base + "/api/print?name=x.docx' 2>/dev/null") == "415");
    CHECK(sh(curl + auth + "--data-binary @" + state + "/doc.pdf '" + base + "/api/print?name=x.pdf&pages=1;id' 2>/dev/null") == "400");
    CHECK(sh(curl + "-b " + jar + " --data-binary @" + state + "/doc.pdf '" + base + "/api/print?name=x.pdf' 2>/dev/null") == "403");

    // Change the default printer from the web page.
    CHECK(sh("curl -s " + auth + "-X POST '" + base + "/api/default?printer=Brother_HL-2240_series'").find("\"ok\":true") != std::string::npos);
    wait_for([&] { return controller.snapshot().default_queue == "Brother_HL-2240_series"; });
    CHECK(controller.snapshot().target_queue() == "Brother_HL-2240_series");

    // Note printing goes to the (new) default.
    const auto note = sh("curl -s " + auth + "-H 'Content-Type: text/plain' --data-binary 'hello printer' '" + base + "/api/text'");
    CHECK(note.find("\"ok\":true") != std::string::npos);
    CHECK(read_file(state + "/last_printed") == "hello printer\n");
    CHECK(read_file(state + "/lp_calls").find("-d Brother_HL-2240_series -n 1 -t Note -o cpi=12") != std::string::npos);

    // Jobs from all queues, tagged with their queue; cancel by job id.
    controller.request_refresh();
    wait_for([&] { return controller.snapshot().jobs.size() >= 3; });
    snap = controller.snapshot();
    CHECK(snap.jobs.size() >= 3);
    CHECK(std::any_of(snap.jobs.begin(), snap.jobs.end(), [](const PrintJob& j) { return j.queue == "Canon_L100"; }));
    CHECK(std::any_of(snap.jobs.begin(), snap.jobs.end(), [](const PrintJob& j) { return j.queue == "Brother_HL-2240_series"; }));
    const int first_job = snap.jobs.front().id;
    CHECK(sh("curl -s " + auth + "-X POST '" + base + "/api/cancel?id=" + std::to_string(first_job) + "'").find("\"ok\":true") != std::string::npos);
    CHECK(read_file(state + "/cancel_calls").find(std::to_string(first_job)) != std::string::npos);
    CHECK(sh("curl -s " + auth + "-X POST '" + base + "/api/cancel?id=999'").find("another user") != std::string::npos);

    // UI-side async print of a local file to a specific printer.
    PrintOptions local;
    local.queue = "Canon_L100";
    local.copies = 2;
    controller.print_file_async(state + "/doc.pdf", local);
    wait_for([&] { return controller.snapshot().last_event.text.find("doc.pdf: job") != std::string::npos; });
    CHECK(read_file(state + "/lp_calls").find("-d Canon_L100 -n 2 -t doc.pdf") != std::string::npos);
    CHECK(fs::exists(state + "/doc.pdf"));  // local files are never deleted

    // Unplugging the Brother shows its queue as disconnected.
    fs::remove_all(usb_root + "/1-1.3");
    controller.request_refresh();
    wait_for([&] { auto s = controller.snapshot(); auto* p = s.find("Brother_HL-2240_series"); return p && !p->connected; });
    CHECK(!controller.snapshot().find("Brother_HL-2240_series")->connected);
    CHECK(controller.snapshot().find("Canon_L100")->connected);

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
