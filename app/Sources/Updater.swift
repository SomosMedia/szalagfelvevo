// Szalagfelvevő – beépített frissítő (GitHub: SomosMedia/szalagfelvevo, nyilvános tároló)
//
// Forrás: a tároló main ágán a kiadas/latest.json írja le a legújabb verziót
// ({"version","file","size","sha256","notes"}), a zip a kiadas/ mappában van,
// mindkettő a raw.githubusercontent.com címről töltődik le.
//
// Menet: kiadás lekérdezése → (ha újabb) sáv a felületen → „Frissítés” → megerősítés a
// kiadási megjegyzésekkel → zip letöltése → kicsomagolás (ditto) → ellenőrzés (bundle id,
// verzió, codesign) → karantén levétele → segédszkript indítása (megvárja a kilépést, a régit
// elteszi ~/Library/Application Support/Szalagfelvevo/elozo_verzio/ alá, bemásolja az újat,
// elindítja) → kilépés a szokásos úton. Felvétel vagy lezárás közben soha nem telepít.

import SwiftUI
import AppKit
import Foundation
import CryptoKit

struct ReleaseInfo: Equatable {
    let version: String
    let tag: String
    let notes: String
    let assetName: String
    let assetURL: URL
    let assetSize: Int64
    let sha256: String
}

final class Updater: NSObject, ObservableObject, URLSessionDownloadDelegate {
    enum Phase: Equatable {
        case idle
        case checking
        case available
        case downloading(Double)
        case preparing
        case ready
        case installing
        case failed(String)
    }

    static let repo = "SomosMedia/szalagfelvevo"
    static let rawBase = "https://raw.githubusercontent.com/SomosMedia/szalagfelvevo/main/kiadas/"
    static let bundleID = "local.szalagfelvevo"
    static let interval: TimeInterval = 6 * 3600
    private static let lastCheckKey = "updateLastCheck"

    @Published private(set) var phase: Phase = .idle
    @Published private(set) var release: ReleaseInfo?

    /// true, ha éppen felvétel vagy lezárás fut – ilyenkor nem telepítünk.
    var isBusy: () -> Bool = { false }

    let currentVersion = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "0"
    private var session: URLSession?
    private var downloadTask: URLSessionDownloadTask?
    private var workDir: URL?
    private var preparedApp: URL?
    private var periodic: Timer?

    // MARK: Ellenőrzés

    /// Indításkor (~5 mp múlva) és utána óránként: legfeljebb 6 óránként kérdez rá.
    func startAutomaticChecks() {
        DispatchQueue.main.asyncAfter(deadline: .now() + 5) { [weak self] in self?.autoCheckIfDue() }
        let t = Timer(timeInterval: 3600, repeats: true) { [weak self] _ in self?.autoCheckIfDue() }
        RunLoop.main.add(t, forMode: .common)
        periodic = t
    }

    private func autoCheckIfDue() {
        let last = UserDefaults.standard.double(forKey: Self.lastCheckKey)
        let since = Date().timeIntervalSince1970 - last
        guard since >= Self.interval else { return }
        check(manual: false)
    }

    func check(manual: Bool) {
        switch phase {
        case .checking, .downloading, .preparing, .installing: return
        case .ready:
            if manual { promptInstall() }
            return
        default: break
        }
        phase = .checking
        let url = URL(string: Self.rawBase + "latest.json")!
        var req = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 20)
        req.setValue("Szalagfelvevo/\(currentVersion)", forHTTPHeaderField: "User-Agent")
        Log.write("Frissítés: ellenőrzés (\(manual ? "kézi" : "automatikus")), jelenlegi verzió \(currentVersion)")
        URLSession.shared.dataTask(with: req) { [weak self] data, resp, err in
            DispatchQueue.main.async { self?.handleCheck(manual: manual, data: data, resp: resp, err: err) }
        }.resume()
    }

    func handleCheck(manual: Bool, data: Data?, resp: URLResponse?, err: Error?) {
        let code = (resp as? HTTPURLResponse)?.statusCode ?? 0
        func fail(_ why: String) {
            Log.write("Frissítés: ellenőrzés sikertelen – \(why)")
            phase = release != nil ? .available : .idle
            if manual { info("Nem sikerült ellenőrizni a frissítéseket.", why) }
        }
        if let err { return fail("hálózati hiba: \(err.localizedDescription)") }
        UserDefaults.standard.set(Date().timeIntervalSince1970, forKey: Self.lastCheckKey)
        if code == 404 {
            // Még nincs közzétett kiadás a tárolóban.
            Log.write("Frissítés: nincs közzétett kiadás (HTTP 404)")
            phase = .idle
            if manual { info("A legfrissebb verzió van fent (\(currentVersion)).", nil) }
            return
        }
        guard code == 200, let data,
              let j = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else {
            return fail("HTTP \(code)")
        }
        let ver = (j["version"] as? String ?? "").trimmingCharacters(in: .whitespaces)
        let tag = "v" + ver
        guard !ver.isEmpty, Self.parse(ver) != nil else { return fail("érvénytelen verzió: \(ver)") }
        guard Self.compare(ver, currentVersion) > 0 else {
            Log.write("Frissítés: a legfrissebb kiadás \(tag), nincs újabb")
            release = nil
            phase = .idle
            if manual { info("A legfrissebb verzió van fent (\(currentVersion)).", nil) }
            return
        }
        let name = j["file"] as? String ?? ""
        guard name.hasPrefix("Szalagfelvevo-"), name.lowercased().hasSuffix(".zip"), !name.contains("/"),
              let u = URL(string: Self.rawBase + name) else {
            return fail("a \(tag) kiadásban nincs Szalagfelvevo-*.zip csomag")
        }
        let r = ReleaseInfo(version: ver, tag: tag,
                            notes: (j["notes"] as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines),
                            assetName: name, assetURL: u,
                            assetSize: (j["size"] as? NSNumber)?.int64Value ?? 0,
                            sha256: (j["sha256"] as? String ?? "").lowercased())
        Log.write("Frissítés: új verzió érhető el: \(ver) (\(name), \(r.assetSize) bájt)")
        release = r
        phase = .available
        if manual { promptInstall() }
    }

    // MARK: Verziószám

    static func parse(_ v: String) -> [Int]? {
        let parts = v.split(separator: ".").map { Int($0) }
        if parts.isEmpty || parts.contains(where: { $0 == nil }) { return nil }
        return parts.map { $0! }
    }

    /// >0: a újabb, 0: egyezik, <0: b újabb.
    static func compare(_ a: String, _ b: String) -> Int {
        let x = parse(a) ?? [0], y = parse(b) ?? [0]
        for i in 0..<max(x.count, y.count) {
            let p = i < x.count ? x[i] : 0, q = i < y.count ? y[i] : 0
            if p != q { return p < q ? -1 : 1 }
        }
        return 0
    }

    // MARK: Megerősítés, letöltés

    /// A „Frissítés” gomb.
    func promptInstall() {
        guard let r = release else { return }
        if isBusy() {
            Log.write("Frissítés: elhalasztva – felvétel vagy lezárás folyamatban")
            info("Felvétel közben nem lehet frissíteni.", "A felvétel leállítása és lezárása után próbáld újra.")
            return
        }
        if phase == .ready { return installPrepared() }
        guard phase == .available || isFailed else { return }
        let a = NSAlert()
        a.messageText = "Új verzió érhető el: \(r.version)"
        a.informativeText = "A jelenlegi verzió: \(currentVersion). A frissítés letöltése után a program kilép, a helyére kerül az új verzió, és magától újraindul."
        if !r.notes.isEmpty { a.accessoryView = Self.notesView(r.notes) }
        a.addButton(withTitle: "Frissítés most")
        a.addButton(withTitle: "Később")
        a.buttons[1].keyEquivalent = "\u{1b}"
        guard a.runModal() == .alertFirstButtonReturn else {
            Log.write("Frissítés: a felhasználó elhalasztotta")
            return
        }
        if isBusy() { return promptInstall() }
        startDownload(r)
    }

    private var isFailed: Bool { if case .failed = phase { return true }; return false }

    private static func notesView(_ notes: String) -> NSView {
        let sv = NSScrollView(frame: NSRect(x: 0, y: 0, width: 360, height: 160))
        sv.hasVerticalScroller = true
        sv.borderType = .bezelBorder
        let tv = NSTextView(frame: sv.contentView.bounds)
        tv.isEditable = false
        tv.isSelectable = true
        tv.autoresizingMask = [.width]
        tv.textContainerInset = NSSize(width: 4, height: 4)
        tv.font = NSFont.systemFont(ofSize: NSFont.smallSystemFontSize)
        tv.string = "Újdonságok:\n\n" + notes
        sv.documentView = tv
        return sv
    }

    private func startDownload(_ r: ReleaseInfo) {
        cleanupWork()
        let dir = FileManager.default.temporaryDirectory
            .appendingPathComponent("Szalagfelvevo-frissites-\(UUID().uuidString.prefix(8))")
        do { try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true) }
        catch { return failed("Nem hozható létre az ideiglenes mappa: \(error.localizedDescription)") }
        workDir = dir
        Log.write("Frissítés: letöltés indul: \(r.assetURL.absoluteString) → \(dir.path)")
        phase = .downloading(0)
        let cfg = URLSessionConfiguration.ephemeral
        cfg.httpAdditionalHeaders = ["User-Agent": "Szalagfelvevo/\(currentVersion)"]
        cfg.timeoutIntervalForRequest = 60
        let s = URLSession(configuration: cfg, delegate: self, delegateQueue: .main)
        session = s
        let t = s.downloadTask(with: r.assetURL)
        downloadTask = t
        t.resume()
    }

    func urlSession(_ session: URLSession, downloadTask: URLSessionDownloadTask, didWriteData bytesWritten: Int64,
                    totalBytesWritten: Int64, totalBytesExpectedToWrite: Int64) {
        let total = totalBytesExpectedToWrite > 0 ? totalBytesExpectedToWrite : (release?.assetSize ?? 0)
        if total > 0 { phase = .downloading(min(1, Double(totalBytesWritten) / Double(total))) }
    }

    func urlSession(_ session: URLSession, downloadTask: URLSessionDownloadTask, didFinishDownloadingTo location: URL) {
        // A fájlt még ebben a hívásban át kell helyezni.
        guard let dir = workDir, let r = release else { return }
        let code = (downloadTask.response as? HTTPURLResponse)?.statusCode ?? 0
        guard code == 200 else {
            Log.write("Frissítés: letöltés HTTP \(code)")
            return
        }
        let zip = dir.appendingPathComponent(r.assetName)
        do {
            try? FileManager.default.removeItem(at: zip)
            try FileManager.default.moveItem(at: location, to: zip)
        } catch {
            Log.write("Frissítés: a letöltött fájl nem helyezhető át: \(error.localizedDescription)")
            return
        }
        let size = (try? FileManager.default.attributesOfItem(atPath: zip.path)[.size] as? NSNumber)?.int64Value ?? 0
        Log.write("Frissítés: letöltve \(size) bájt → \(zip.path)")
        phase = .preparing
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            guard let self else { return }
            let result = self.prepare(zip: zip, in: dir, expect: r)
            DispatchQueue.main.async {
                switch result {
                case .success(let app):
                    self.preparedApp = app
                    self.phase = .ready
                    Log.write("Frissítés: előkészítve, telepítésre kész: \(app.path)")
                    self.installPrepared()
                case .failure(let e):
                    self.failed(e.message)
                }
            }
        }
    }

    func urlSession(_ session: URLSession, task: URLSessionTask, didCompleteWithError error: Error?) {
        defer { session.finishTasksAndInvalidate(); self.session = nil; downloadTask = nil }
        if let error {
            return failed("A letöltés nem sikerült: \(error.localizedDescription)")
        }
        let code = (task.response as? HTTPURLResponse)?.statusCode ?? 0
        if code != 200 { failed("A letöltés nem sikerült (HTTP \(code)).") }
    }

    // MARK: Előkészítés (háttérszálon)

    struct UpdateError: Error { let message: String }

    func prepare(zip: URL, in dir: URL, expect r: ReleaseInfo) -> Result<URL, UpdateError> {
        if !r.sha256.isEmpty {
            guard let d = try? Data(contentsOf: zip) else {
                return .failure(UpdateError(message: "A letöltött csomag nem olvasható."))
            }
            let h = SHA256.hash(data: d).map { String(format: "%02x", $0) }.joined()
            Log.write("Frissítés: SHA-256 \(h) (várt: \(r.sha256))")
            guard h == r.sha256 else {
                return .failure(UpdateError(message: "A letöltött csomag sérült (ellenőrzőösszeg eltér)."))
            }
        }
        let out = dir.appendingPathComponent("kicsomagolva")
        try? FileManager.default.createDirectory(at: out, withIntermediateDirectories: true)
        let (uc, uo) = Self.run("/usr/bin/ditto", ["-x", "-k", zip.path, out.path])
        Log.write("Frissítés: ditto -x -k → kilépési kód \(uc)\(uo.isEmpty ? "" : ": \(uo)")")
        guard uc == 0 else { return .failure(UpdateError(message: "A csomag nem bontható ki.")) }
        let items = (try? FileManager.default.contentsOfDirectory(at: out, includingPropertiesForKeys: nil)) ?? []
        let apps = items.filter { $0.pathExtension == "app" && !$0.lastPathComponent.hasPrefix(".") }
        guard apps.count == 1, let app = apps.first else {
            Log.write("Frissítés: a csomagban \(apps.count) .app található: \(items.map { $0.lastPathComponent })")
            return .failure(UpdateError(message: "A letöltött csomag nem tartalmaz (egyetlen) programot."))
        }
        let plist = NSDictionary(contentsOf: app.appendingPathComponent("Contents/Info.plist")) as? [String: Any] ?? [:]
        let bid = plist["CFBundleIdentifier"] as? String ?? ""
        let ver = plist["CFBundleShortVersionString"] as? String ?? ""
        let build = plist["CFBundleVersion"] as? String ?? ""
        Log.write("Frissítés: csomag: \(app.lastPathComponent), azonosító \(bid), verzió \(ver) (\(build))")
        guard bid == Self.bundleID else {
            return .failure(UpdateError(message: "A letöltött program azonosítója nem egyezik (\(bid))."))
        }
        guard Self.compare(ver, currentVersion) > 0 else {
            return .failure(UpdateError(message: "A letöltött program verziója (\(ver)) nem újabb a jelenlegi \(currentVersion) verziónál."))
        }
        if ver != r.version { Log.write("Frissítés: figyelem – a címke \(r.tag), a csomag verziója \(ver)") }
        let (cc, co) = Self.run("/usr/bin/codesign", ["-v", "--deep", app.path])
        Log.write("Frissítés: codesign -v --deep → \(cc)\(co.isEmpty ? "" : ": \(co)")")
        guard cc == 0 else { return .failure(UpdateError(message: "A letöltött program aláírása sérült.")) }
        let (xc, xo) = Self.run("/usr/bin/xattr", ["-dr", "com.apple.quarantine", app.path])
        Log.write("Frissítés: karantén levétele → \(xc)\(xo.isEmpty ? "" : ": \(xo)")")
        return .success(app)
    }

    @discardableResult
    static func run(_ exe: String, _ args: [String]) -> (Int32, String) {
        let p = Process()
        p.executableURL = URL(fileURLWithPath: exe)
        p.arguments = args
        let pipe = Pipe()
        p.standardOutput = pipe
        p.standardError = pipe
        do { try p.run() } catch { return (-1, error.localizedDescription) }
        let data = pipe.fileHandleForReading.readDataToEndOfFile()
        p.waitUntilExit()
        let s = String(data: data, encoding: .utf8)?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        return (p.terminationStatus, String(s.prefix(600)))
    }

    // MARK: Telepítés

    private func installPrepared() {
        guard let newApp = preparedApp, let dir = workDir, let r = release else { return }
        if isBusy() {
            Log.write("Frissítés: telepítés elhalasztva – felvétel vagy lezárás folyamatban (kész csomag megtartva)")
            info("Felvétel közben nem lehet frissíteni.", "Az új verzió le van töltve. A felvétel lezárása után kattints a „Frissítés” gombra.")
            return
        }
        let dest = Bundle.main.bundlePath
        if dest.contains("/AppTranslocation/") {
            Log.write("Frissítés: a program karanténból fut (\(dest)) – nem frissíthető helyben")
            return failed("A program ideiglenes helyről fut. Húzd át a Programok mappába, indítsd onnan, és próbáld újra.")
        }
        let fm = FileManager.default
        let parent = (dest as NSString).deletingLastPathComponent
        let needsAdmin = !(fm.isWritableFile(atPath: parent) && fm.isWritableFile(atPath: dest))
        let backup = fm.homeDirectoryForCurrentUser
            .appendingPathComponent("Library/Application Support/Szalagfelvevo/elozo_verzio")
        do { try fm.createDirectory(at: backup, withIntermediateDirectories: true) }
        catch { return failed("Nem hozható létre a mentési mappa: \(error.localizedDescription)") }

        let helper = dir.appendingPathComponent("frissito.sh")
        let steps = dir.appendingPathComponent("csere.sh")
        do {
            try Self.helperScript.write(to: helper, atomically: true, encoding: .utf8)
            try Self.stepsScript.write(to: steps, atomically: true, encoding: .utf8)
        } catch { return failed("A frissítő szkript nem írható: \(error.localizedDescription)") }

        let args = ["/bin/bash", helper.path,
                    String(getpid()), dest, newApp.path, backup.path, Log.url.path, dir.path,
                    needsAdmin ? "admin" : "user", steps.path, "\(getuid()):\(getgid())"]
        Log.write("Frissítés: \(currentVersion) → \(r.version); cél: \(dest); régi verzió ide: \(backup.path); mód: \(needsAdmin ? "rendszergazdai jelszóval" : "felhasználói")")
        Log.flush()
        guard let pid = Self.spawnDetached(args, logPath: Log.url.path) else {
            return failed("A frissítő nem indítható el.")
        }
        Log.write("Frissítés: segédfolyamat elindítva (PID \(pid)), kilépés a szokásos úton…")
        phase = .installing
        // NEM a fő dispatch sorból hívjuk a terminate-et: az AppKit a kilépés-válaszra várva nem engedné
        // lefutni a fő sor további blokkjait (az eszköz bezárásának visszajelzését), és a program beragadna.
        // A performSelector a futási ciklus időzítőjén keresztül hív, így a fő sor szabad marad.
        NSApp.perform(#selector(NSApplication.terminate(_:)), with: nil, afterDelay: 0.3)
    }

    /// Új munkamenetben (setsid) indítja, hogy a program kilépése ne vigye magával.
    private static func spawnDetached(_ args: [String], logPath: String) -> pid_t? {
        var attr: posix_spawnattr_t?
        var fa: posix_spawn_file_actions_t?
        posix_spawnattr_init(&attr)
        posix_spawn_file_actions_init(&fa)
        defer { posix_spawnattr_destroy(&attr); posix_spawn_file_actions_destroy(&fa) }
        posix_spawnattr_setflags(&attr, Int16(POSIX_SPAWN_SETSID))
        posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0)
        posix_spawn_file_actions_addopen(&fa, 1, logPath, O_WRONLY | O_APPEND | O_CREAT, 0o644)
        posix_spawn_file_actions_adddup2(&fa, 1, 2)
        var cargs: [UnsafeMutablePointer<CChar>?] = args.map { strdup($0) }
        cargs.append(nil)
        defer { cargs.forEach { free($0) } }
        var pid: pid_t = 0
        let rc = posix_spawn(&pid, args[0], &fa, &attr, cargs, environ)
        if rc != 0 { Log.write("Frissítés: posix_spawn hiba \(rc)"); return nil }
        return pid
    }

    private func failed(_ msg: String) {
        Log.write("Frissítés HIBA: \(msg)")
        phase = .failed(msg)
        preparedApp = nil
        info("A frissítés nem sikerült.", msg)
    }

    private func cleanupWork() {
        if let d = workDir { try? FileManager.default.removeItem(at: d) }
        workDir = nil
        preparedApp = nil
    }

    private func info(_ title: String, _ text: String?) {
        let a = NSAlert()
        a.messageText = title
        if let text { a.informativeText = text }
        a.addButton(withTitle: "OK")
        a.runModal()
    }

    // MARK: Segédszkriptek

    /// $1 PID, $2 cél .app, $3 új .app, $4 mentési mappa, $5 napló, $6 munkamappa, $7 user|admin, $8 csere.sh, $9 uid:gid
    static let helperScript = #"""
    #!/bin/bash
    PID="$1"; DEST="$2"; NEW="$3"; BK="$4"; LOG="$5"; WORK="$6"; MODE="$7"; STEPS="$8"; OWNER="$9"
    log() { printf '%s [frissítő] %s\n' "$(date '+%Y-%m-%d %H:%M:%S.000')" "$*" >> "$LOG"; }
    # Csak a program kilépése után írunk a naplóba (a program a saját pozíciójáról ír, nem hozzáfűzéssel).
    n=0
    while kill -0 "$PID" 2>/dev/null; do
      n=$((n+1))
      if [ "$n" -gt 240 ]; then sleep 1; log "HIBA: a program (PID $PID) 120 mp alatt sem lépett ki – a frissítés elmarad"; rm -rf "$WORK"; /usr/bin/osascript -e 'display alert "A Szalagfelvevő frissítése nem sikerült" message "A program nem lépett ki időben. Lépj ki belőle (Cmd-Q), indítsd újra, és nyomd meg újra a Frissítés gombot."' >/dev/null 2>&1 & exit 1; fi
      sleep 0.5
    done
    log "A program (PID $PID) kilépett $((n/2)) mp után; csere ($MODE mód): $NEW -> $DEST"
    if [ "$MODE" = "admin" ]; then
      /usr/bin/osascript \
        -e 'on run argv' \
        -e 'set cmd to "/bin/bash"' \
        -e 'repeat with a in argv' \
        -e 'set cmd to cmd & " " & quoted form of (a as text)' \
        -e 'end repeat' \
        -e 'do shell script cmd with prompt "A Szalagfelvevő frissítéséhez rendszergazdai jelszó kell." with administrator privileges' \
        -e 'end run' \
        "$STEPS" "$DEST" "$NEW" "$BK" "$LOG" "$OWNER" >> "$LOG" 2>&1
      rc=$?
    else
      /bin/bash "$STEPS" "$DEST" "$NEW" "$BK" "$LOG" "$OWNER"
      rc=$?
    fi
    if [ "$rc" -eq 0 ]; then
      log "Sikeres csere, az új verzió indítása: $DEST"
    else
      log "HIBA: a csere nem sikerült (kód $rc) – a meglévő program indítása"
    fi
    if [ -d "$DEST" ]; then /usr/bin/open "$DEST" || log "HIBA: open sikertelen"; else log "HIBA: nincs program a célhelyen: $DEST"; fi
    rm -rf "$WORK"
    log "Kész"
    exit "$rc"
    """#

    /// $1 cél .app, $2 új .app, $3 mentési mappa, $4 napló, $5 uid:gid
    static let stepsScript = #"""
    #!/bin/bash
    DEST="$1"; NEW="$2"; BK="$3"; LOG="$4"; OWNER="$5"
    log() { printf '%s [frissítő] %s\n' "$(date '+%Y-%m-%d %H:%M:%S.000')" "$*" >> "$LOG"; }
    NAME="$(basename "$DEST")"
    TMP="$BK/.folyamatban"
    mkdir -p "$BK" || { log "HIBA: a mentési mappa nem hozható létre: $BK"; exit 2; }
    rm -rf "$TMP"; mkdir -p "$TMP" || { log "HIBA: nem írható: $BK"; exit 2; }
    if [ -e "$DEST" ]; then
      mv "$DEST" "$TMP/$NAME" || { log "HIBA: a régi verzió nem helyezhető át ide: $BK"; rm -rf "$TMP"; exit 3; }
    fi
    if ! /usr/bin/ditto "$NEW" "$DEST"; then
      log "HIBA: az új verzió nem másolható ide: $DEST – a régit visszaállítom"
      rm -rf "$DEST"
      mv "$TMP/$NAME" "$DEST" && log "Régi verzió visszaállítva"
      rm -rf "$TMP"
      exit 4
    fi
    /usr/bin/xattr -dr com.apple.quarantine "$DEST" 2>/dev/null
    # Csak az utolsó előző verziót tartjuk meg.
    find "$BK" -mindepth 1 -maxdepth 1 ! -name .folyamatban -exec rm -rf {} + 2>/dev/null
    if [ -e "$TMP/$NAME" ]; then mv "$TMP/$NAME" "$BK/$NAME" && log "Régi verzió elmentve: $BK/$NAME"; fi
    rm -rf "$TMP"
    if [ "$(id -u)" = "0" ]; then chown -R "$OWNER" "$BK" 2>/dev/null; fi
    log "Új verzió bemásolva: $DEST"
    exit 0
    """#
}

// MARK: - Felület: frissítési sáv

struct UpdateBanner: View {
    @ObservedObject var updater: Updater
    @EnvironmentObject var m: AppModel

    var body: some View {
        if let r = updater.release, show {
            HStack(spacing: 8) {
                Image(systemName: "arrow.down.circle.fill").foregroundColor(.accentColor)
                VStack(alignment: .leading, spacing: 2) {
                    Text("Új verzió érhető el: \(r.version)").font(.callout.weight(.semibold))
                    if let sub { Text(sub).font(.caption).foregroundColor(.secondary) }
                }
                Spacer(minLength: 4)
                if case .downloading(let p) = updater.phase {
                    ProgressView(value: p).frame(width: 60)
                } else if updater.phase == .preparing || updater.phase == .installing {
                    ProgressView().controlSize(.small)
                } else {
                    Button("Frissítés") { updater.promptInstall() }
                        .controlSize(.small)
                        .disabled(m.recording || m.finishing)
                        .help(m.recording || m.finishing ? "Felvétel vagy lezárás közben nem lehet frissíteni." : "Az új verzió letöltése és telepítése")
                }
            }
            .padding(8)
            .background(RoundedRectangle(cornerRadius: 6).fill(Color.accentColor.opacity(0.12)))
        }
    }

    private var show: Bool {
        switch updater.phase {
        case .idle, .checking: return updater.release != nil
        default: return true
        }
    }

    private var sub: String? {
        switch updater.phase {
        case .downloading(let p): return "Letöltés… \(Int(p * 100))%"
        case .preparing: return "Ellenőrzés…"
        case .ready: return "Letöltve, telepítésre kész"
        case .installing: return "Telepítés, újraindítás…"
        case .failed: return "Az előző próbálkozás nem sikerült"
        default: return (m.recording || m.finishing) ? "Felvétel után frissíthető" : nil
        }
    }
}
