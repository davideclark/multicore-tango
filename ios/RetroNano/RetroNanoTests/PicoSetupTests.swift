import XCTest
@testable import RetroNano

/// The Pico's WiFi and controller replies, in the formats its shell prints (read from Amiga-1, 2026-12-14), and the
/// Machines page's rules on Amiga-1's real `menu` lines and system.json. As Android's PicoSetupTest and MachinesTest.
final class PicoSetupTests: XCTestCase {
    func testStatus() {
        let line = "connected: My Office  192.168.1.68  -48 dBm"
        XCTAssertEqual(PicoSetup.status([line]),
                       PicoSetup.WifiStatus(connected: true, ssid: "My Office", ip: "192.168.1.68", rssi: -48, text: line))
        XCTAssertFalse(PicoSetup.status(["not connected (trying Home)"]).connected)
        XCTAssertEqual(PicoSetup.status(["not connected (trying Home)"]).text, "not connected (trying Home)")
    }

    func testSaved() {
        XCTAssertEqual(PicoSetup.saved(["1* myoffice", "2  My Phone", "3  Cafe (no password)", "(* = connected)"]), [
            PicoSetup.Saved(ssid: "myoffice", connected: true, noPassword: false),
            PicoSetup.Saved(ssid: "My Phone", connected: false, noPassword: false),
            PicoSetup.Saved(ssid: "Cafe", connected: false, noPassword: true),
        ])
    }

    func testScan() {
        let f = PicoSetup.scan(["scanning...",
                                "myoffice                          -40 dBm  ch  1  WPA2            [saved]",
                                "Home                              -74 dBm  ch  6  WPA2"])
        XCTAssertEqual(f, [PicoSetup.Found(ssid: "myoffice", rssi: -40, channel: 1, security: "WPA2", saved: true),
                           PicoSetup.Found(ssid: "Home", rssi: -74, channel: 6, security: "WPA2", saved: false)])
    }

    func testPads() {
        let (p, scanning) = PicoSetup.pads(["pad u0 usb 12cf:0c05 - 0 connected Mouse",
                                            "pad b0 bt aa:bb:cc:dd:ee:ff 80 1 connected Wireless Controller", "scanning"])
        XCTAssertTrue(scanning)
        XCTAssertEqual(p[0], PicoSetup.Pad(id: "u0", bluetooth: false, address: "12cf:0c05", battery: nil, power: 0,
                                           connected: true, name: "Mouse"))
        XCTAssertEqual(p[1], PicoSetup.Pad(id: "b0", bluetooth: true, address: "aa:bb:cc:dd:ee:ff", battery: 80, power: 1,
                                           connected: true, name: "Wireless Controller"))
    }

    func testQuoting() {
        XCTAssertEqual(PicoSetup.quote("Dave's \"5G\""), "\"Dave's \\\"5G\\\"\"")
    }

    // MARK: - Machines

    private let menuLines = [
        "T\tSystem\tCPU:\t1\t0=68000|1=68020", "C\tSystem\tChipset:\t1\t0=OCS-A500|1=OCS-A1000|2=ECS|3=AGA",
        "K\tSystem\tKickstart:\t1\t0=1.3|1=3.1|2=3.2", "Y\tSystem\tChipmem:\t1\t0=512kB|1=1MB|2=1.5MB|3=2MB",
        "X\tSystem\tSlowmem:\t1\t0=None|1=512kB|2=1MB|3=1.5MB", "Q\tSystem\tFastmem:\t1\t0=None|1=2MB|2=4MB|3=5.5MB",
        "Z\tSystem\tTurbo:\t0\t0=None|1=Chip|2=Kick|3=Both", "U\tSystem\tTurbo data:\t0\t0=Disabled|1=Enabled",
        "V\tSystem\tVideo:\t0\t0=PAL|1=NTSC", "J\tSystem\tSwap Joyst:\t0\t0=Off|1=On", "D\tStorage\tDrives:\t0\t0=1|1=2|2=3|3=4",
        "I\tStorage\tIDE\t1\t0=Disabled|1=Enabled", "A\tSettings\tVolume:\t0\t0=Mute|1=25%|2=50%|3=75%|4=100%", "end",
    ]
    private var sys: JSONValue {
        try! JSONValue.parse(#"{"system":"Amiga-1","kickstarts":{"0":"1.3","1":"3.1","2":"2.04"},"profiles":["A500","A1200"],"machines":{"A500":{"T":0,"C":0,"K":0,"Y":0,"X":1,"Q":0},"A1200":{"T":1,"C":3,"K":1,"Y":3,"X":0,"Q":0,"D":1}}}"#)
    }
    private var menu: [String: Machines.Option] { Machines.parseMenu(menuLines)! }
    private func def(_ s: JSONValue, _ m: String) -> [String: Int] {
        Dictionary(Machines.machines(s).first { $0.0 == m }!.1, uniquingKeysWith: { $1 })
    }

    func testMenuAndOptions() {
        XCTAssertNil(Machines.parseMenu(Array(menuLines.dropLast())))   // no "end": old firmware
        XCTAssertEqual(menu["C"]?.label, "Chipset")
        let opts = Machines.options(menu, kickstarts: Machines.kickstarts(sys))
        XCTAssertEqual(opts.map(\.id), "TCKYXQZUVID".map(String.init))
        let k = opts.first { $0.id == "K" }!.values                  // the card's own
        XCTAssertEqual(k.map(\.0), [0, 1, 2]); XCTAssertEqual(k.map(\.1), ["1.3", "3.1", "2.04"])
        let d = opts.first { $0.id == "D" }!
        XCTAssertEqual(d.values[0].0, -1); XCTAssertEqual(d.values[0].1, "Auto (one per disk)")
        XCTAssertEqual(d.label, "Floppy drives")
    }

    func testSetAddRemove() throws {
        let s1 = try Machines.edit(sys, action: "set", name: "A1200", values: ["Q": 2, "D": -1], copyOf: nil, menu: menu, used: 3)
        XCTAssertEqual(def(s1, "A1200")["Q"], 2)
        XCTAssertNil(def(s1, "A1200")["D"])
        XCTAssertEqual(s1["system"]?.string, "Amiga-1")                 // the rest kept
        let s2 = try Machines.edit(sys, action: "add", name: "  A1200   fast ", values: ["Z": 3], copyOf: "A1200", menu: menu, used: 0)
        XCTAssertEqual(Machines.order(s2), ["A500", "A1200", "A1200 fast"])
        XCTAssertEqual(def(s2, "A1200 fast")["Z"], 3)
        let s3 = try Machines.edit(s2, action: "remove", name: "A1200 fast", values: [:], copyOf: nil, menu: menu, used: 0)
        XCTAssertEqual(Machines.order(s3), ["A500", "A1200"])
    }

    func testRefusals() {
        XCTAssertThrowsError(try Machines.edit(sys, action: "remove", name: "A500", values: [:], copyOf: nil, menu: menu, used: 2))
        XCTAssertThrowsError(try Machines.edit(sys, action: "add", name: "A500", values: [:], copyOf: "A1200", menu: menu, used: 0))
        XCTAssertThrowsError(try Machines.edit(sys, action: "set", name: "A500", values: ["K": 5], copyOf: nil, menu: menu, used: 0))
        XCTAssertThrowsError(try Machines.edit(sys, action: "set", name: "A500", values: ["C": 9], copyOf: nil, menu: menu, used: 0))
        XCTAssertThrowsError(try Machines.edit(sys, action: "set", name: "A500", values: ["A": 1], copyOf: nil, menu: menu, used: 0))
    }
}
