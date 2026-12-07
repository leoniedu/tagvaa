import AuthenticationServices
import CoreBluetooth
import Foundation
import HealthKit
import TagvaaCore
import UIKit

/// What this phone saw of a team Tag on its last visit.
struct TagSeen {
    var hello: Hello
    var lastSync: Date?
    var keysMatch: Bool
}

/// The app's state for the whole process: the account, the team and, once ready, sync with Tags in range.
@MainActor
final class AppModel: ObservableObject {
    static let shared = AppModel()

    @Published var state: TeamState = .signedOut
    /// A member link waiting for sign-in, or for the person's name.
    @Published var pendingLink: InviteLink?
    @Published var linkNeedsName = false
    @Published var message: String?

    @Published var teamTags: Set<String> = []
    @Published var boats: [BoatEntry] = []
    @Published var outings: [ListedOuting] = []
    /// The team's members, user id to name; kept per team so crews read offline.
    @Published var memberNames: [String: String] = [:]
    /// Outings this phone saved to Apple Health, per team.
    @Published var healthSaved: Set<String> = []
    @Published var tagSeen: [String: TagSeen] = [:]
    @Published var syncLine: String?
    /// Why Tags cannot be reached: Bluetooth off or not allowed.
    @Published var bluetoothLine: String?
    @Published var unclaimed: [(UUID, String)] = []

    let client: ServiceClient
    let account: Account
    let privacyURL: URL?

    private(set) var store: OutingStore?
    private(set) var feed: OutingsFeed?
    private var syncer: Syncer?
    private var context: TeamContext?
    private let ble = BLECentral()
    private var planner = VisitPlanner()
    private var loop: Task<Void, Never>?
    private var active = false
    private var claiming = false
    private var lastUpload = Date.distantPast
    private var pendingUploads = 0
    private var tagsWithWork: Set<String> = []
    private var summarizing = false
    private var laneTail: Task<Void, Never>?

    static let tick: Duration = .seconds(5)
    static let uploadRetry: TimeInterval = 30

    private init() {
        let info = Bundle.main.infoDictionary ?? [:]
        let service = (info["TagvaaServiceURL"] as? String).flatMap(URL.init(string:)) ?? URL(string: "http://localhost:8787")!
        privacyURL = (info["TagvaaPrivacyURL"] as? String).flatMap(URL.init(string:))
        client = ServiceClient(baseURL: service)
        account = Account(client: client, keys: KeychainKeyStore(), defaults: .standard)
    }

    func show(_ error: Error) {
        switch error {
        case let e as ServiceError: message = "O serviço recusou (\(e.status) \(e.code))."
        case let e as URLError where e.code == .notConnectedToInternet: message = "Sem internet."
        case AccountError.nameTooLong: message = "Nome longo demais (até \(Account.nameMax) caracteres)."
        case AccountError.lastAdmin: message = "Você é o último admin de uma equipe com outros membros: apague a equipe antes."
        default: message = error.localizedDescription
        }
    }

    // MARK: - Foreground

    /// Each return to the foreground: the team, its Tags and outings are refreshed, then scanning starts.
    func becameActive() async {
        active = true
        do {
            await apply(try await account.refresh())
        } catch {
            show(error)
        }
    }

    /// Leaving the foreground stops the loop, scanning and any connection.
    func resignedActive() {
        active = false
        stopSync()
        planner.reset()
    }

    /// A new team state; once ready, the team's store, list and sync.
    func apply(_ s: TeamState) async {
        state = s
        guard case .ready(let c) = s else {
            stopSync()
            context = nil
            store = nil
            feed = nil
            syncer = nil
            return
        }
        if context != c {
            stopSync()
            do {
                let store = try OutingStore(directory: Self.outingsDirectory.appendingPathComponent(c.team))
                let feed = OutingsFeed(client: client, store: store, team: c.team, keys: c.keys)
                (self.store, self.feed, context) = (store, feed, c)
                syncer = Syncer(client: client, store: store, feed: feed, context: c)
                (pendingUploads, tagsWithWork) = (0, [])
                teamTags = Set(UserDefaults.standard.stringArray(forKey: teamTagsKey(c.team)) ?? [])
                memberNames = UserDefaults.standard.dictionary(forKey: memberNamesKey(c.team)) as? [String: String] ?? [:]
                healthSaved = Set(UserDefaults.standard.stringArray(forKey: healthSavedKey(c.team)) ?? [])
            } catch {
                return show(error)
            }
        }
        if let tags = try? await client.tags(team: c.team) { setTeamTags(Set(tags.map(\.tag))) }
        if let b = try? await account.boats(c) { boats = b }
        if let m = try? await account.members(c) {
            setMemberNames(Dictionary(m.members.map { ($0.user, $0.name) }, uniquingKeysWith: { a, _ in a }))
        }
        await refreshOutings()
        await countWork()
        if active { startSync() }
    }

    /// Each team's outings on this phone, one folder per team.
    static var outingsDirectory: URL {
        FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0].appendingPathComponent("tagvaa")
    }

    private func teamTagsKey(_ team: String) -> String { "teamTags." + team }
    private func memberNamesKey(_ team: String) -> String { "memberNames." + team }
    private func healthSavedKey(_ team: String) -> String { "healthSaved." + team }

    private func setMemberNames(_ names: [String: String]) {
        memberNames = names
        if let c = context { UserDefaults.standard.set(names, forKey: memberNamesKey(c.team)) }
    }

    private func setTeamTags(_ tags: Set<String>) {
        teamTags = tags
        if let c = context { UserDefaults.standard.set(tags.sorted(), forKey: teamTagsKey(c.team)) }
    }

    /// The store, feed and syncer are not thread-safe, and their async methods run off the main actor:
    /// every use goes through this one lane, in call order.
    private func inLane<T>(_ op: @escaping () async throws -> T) async throws -> T {
        let previous = laneTail
        let task = Task { () async throws -> T in
            await previous?.value
            return try await op()
        }
        laneTail = Task { _ = try? await task.value }
        return try await task.value
    }

    /// The team's outing list; then outings without a current summary are analysed in the background.
    func refreshOutings() async {
        guard let feed else { return }
        guard let (visible, todo) = try? await inLane({ () async -> ([ListedOuting], [String]) in
            try? await feed.refresh()
            return (feed.visible, feed.needsSummary())
        }) else { return }
        outings = visible
        summarize(todo, feed)
    }

    private func summarize(_ todo: [String], _ feed: OutingsFeed) {
        guard !summarizing, active, !todo.isEmpty else { return }
        summarizing = true
        Task {
            for outing in todo where active {
                _ = try? await inLane { try await feed.open(outing) }
            }
            if let visible = try? await inLane({ feed.visible }) { outings = visible }
            summarizing = false
        }
    }

    /// The signed-in user's id.
    var me: String? { account.userId }

    /// Marks someone aboard an outing or not, then refreshes the list.
    func setAboard(_ outing: String, user: String, _ aboard: Bool) async {
        guard let feed else { return }
        do {
            try await inLane { try await feed.setAboard(outing, user: user, aboard) }
        } catch {
            show(error)
        }
        await refreshOutings()
    }

    /// Saves an outing to Apple Health; only on the paddler's tap.
    func saveToHealth(_ w: HealthWorkout, outing: String) async {
        do {
            try await HealthWriter.shared.save(w, outing: outing)
            healthSaved.insert(outing)
            if let c = context { UserDefaults.standard.set(healthSaved.sorted(), forKey: healthSavedKey(c.team)) }
        } catch let e as HKError where e.code == .errorAuthorizationDenied {
            message = "O tagvaa não tem permissão para salvar no Saúde. Ative em Ajustes › Saúde › Acesso a Dados e Dispositivos."
        } catch {
            show(error)
        }
    }

    /// First names of who was aboard, for the outing list; ids not in the team are left out.
    func crewLine(_ crew: [String]) -> String {
        crew.compactMap { memberNames[$0] }.map { String($0.split(separator: " ").first ?? Substring($0)) }
            .sorted().joined(separator: ", ")
    }

    /// Decodes and analyses an outing for the outing screen.
    func openOuting(_ outing: String) async throws -> (DecodedOuting, OutingAnalysis) {
        guard let feed else { throw TagError.closed }
        return try await inLane { try await feed.open(outing) }
    }

    // MARK: - Sync loop

    private func startSync() {
        guard loop == nil, syncer != nil else { return }
        ble.start({ [weak self] id in self?.planner.seen(id, at: Date()) },
                  state: { [weak self] s in self?.bluetoothLine = Self.bluetoothLine(s) })
        loop = Task { [weak self] in
            while !Task.isCancelled {
                await self?.tick()
                try? await Task.sleep(for: Self.tick)
            }
        }
    }

    private func stopSync() {
        loop?.cancel()
        loop = nil
        ble.stop()
        ble.disconnectAll()
        keepAwake(false)
        syncLine = nil
        unclaimed = []
    }

    private func tick() async {
        guard active, !claiming, let syncer else { return }
        unclaimed = planner.unclaimed(at: Date()).map { ($0.id, $0.tag) }
        let work = tagsWithWork
        if let id = planner.next(at: Date(), hasWork: { work.contains($0) }) {
            keepAwake(true)
            defer { keepAwake(false) }
            await visit(id, syncer)
            await upload(syncer)
        } else if pendingUploads > 0, Date().timeIntervalSince(lastUpload) >= Self.uploadRetry {
            keepAwake(true)
            defer { keepAwake(false) }
            await upload(syncer)
        }
    }

    /// The screen stays on while a Tag is read or outings upload: auto-lock would end the sync.
    private func keepAwake(_ on: Bool) { UIApplication.shared.isIdleTimerDisabled = on }

    static func bluetoothLine(_ s: CBManagerState) -> String? {
        switch s {
        case .poweredOff: "Bluetooth desligado: ligue para copiar as saídas dos barcos."
        case .unauthorized: "Sem permissão de Bluetooth: Ajustes > tagvaa > Bluetooth."
        case .unsupported: "Este aparelho não tem Bluetooth LE."
        default: nil
        }
    }

    private func showPulling(_ tag: String, _ n: Int) {
        guard n > 0 else { return }
        syncLine = "Copiando \(n) \(n == 1 ? "saída" : "saídas") de \(boatName(tag))… deixe o app aberto"
    }

    /// Outings waiting for upload, and Tags with uploads to confirm, read in the lane.
    private func countWork() async {
        guard let store, let counts = try? await inLane({ () -> (Int, Set<String>) in
            (store.outings(in: .pulled).count, Set(store.outings(in: .uploaded).map(\.tag)))
        }) else { return }
        (pendingUploads, tagsWithWork) = counts
    }

    func boatName(_ tag: String) -> String {
        boats.first { $0.tag == tag }?.boat ?? "Tag " + String(tag.suffix(4))
    }

    private func visit(_ id: UUID, _ syncer: Syncer) async {
        do {
            let transport = try await ble.connect(id)
            defer { ble.disconnect(id) }
            let tags = teamTags
            let progress: @Sendable (String, Int) -> Void = { [weak self] tag, n in
                Task { @MainActor in self?.showPulling(tag, n) }
            }
            let outcome = try await inLane { try await syncer.visit(TagSession(transport), teamTags: tags, progress: progress) }
            planner.visited(id, outcome, at: Date())
            switch outcome {
            case .synced(let h, _, _):
                tagSeen[h.tagId] = TagSeen(hello: h, lastSync: Date(), keysMatch: true)
            case .keysDoNotMatch(let h):
                tagSeen[h.tagId] = TagSeen(hello: h, lastSync: tagSeen[h.tagId]?.lastSync, keysMatch: false)
            case .unclaimed, .foreign:
                break
            }
        } catch {
            planner.busy(id, at: Date())
        }
    }

    private func upload(_ syncer: Syncer) async {
        lastUpload = Date()
        await countWork()
        if pendingUploads > 0 {
            syncLine = "Enviando \(pendingUploads) \(pendingUploads == 1 ? "saída" : "saídas")…"
            _ = try? await inLane { await syncer.uploadPending() }
        }
        await refreshOutings()
        await countWork()
        let pending = pendingUploads
        syncLine = pending == 0 ? nil : "\(pending) \(pending == 1 ? "envio pendente" : "envios pendentes")"
    }

    /// Claims an unclaimed Tag in range for the team; it syncs at once.
    func claim(_ id: UUID, boat: String, boatClass: BoatClass) async throws {
        guard case .ready(let c) = state else { return }
        claiming = true
        defer { claiming = false }
        let transport = try await ble.connect(id)
        defer { ble.disconnect(id) }
        let h = try await claimTag(TagSession(transport), account: account, client: client, context: c, boat: boat,
                                   boatClass: boatClass)
        setTeamTags(teamTags.union([h.tagId]))
        planner.visited(id, .synced(h, pulled: 0, confirmed: 0), at: .distantPast)
        unclaimed.removeAll { $0.0 == id }
        if let b = try? await account.boats(c) { boats = b }
    }

    // MARK: - Team

    func createTeam(name: String, memberName: String) async throws {
        await apply(try await account.createTeam(name: name, memberName: memberName))
    }

    /// Joins the team of the link waiting for a name.
    func join(memberName: String) async throws {
        guard let link = pendingLink else { return }
        let s = try await account.join(link, memberName: memberName)
        pendingLink = nil
        linkNeedsName = false
        await apply(s)
    }

    func pick(_ team: String) async {
        account.pick(team)
        await becameActive()
    }

    func setBoat(_ e: BoatEntry) async throws {
        guard let c = context else { return }
        try await account.setBoat(c, e)
        boats = try await account.boats(c)
    }

    func signOut() async {
        await account.signOut()
        await apply(.signedOut)
    }

    /// Deletes the team on the service, its keys and its outings on this phone.
    func deleteTeam() async throws {
        guard let c = context else { return }
        try await account.deleteTeam(c)
        UserDefaults.standard.removeObject(forKey: teamTagsKey(c.team))
        await becameActive()
        try? FileManager.default.removeItem(at: Self.outingsDirectory.appendingPathComponent(c.team))
    }

    /// Deletes the account on the service, every team's keys and all outings on this phone.
    func deleteAccount() async throws {
        try await account.deleteAccount()
        if let c = context { UserDefaults.standard.removeObject(forKey: teamTagsKey(c.team)) }
        await apply(.signedOut)
        try? FileManager.default.removeItem(at: Self.outingsDirectory)
    }

    // MARK: - Sign-in and links

    func signIn(_ credential: ASAuthorizationAppleIDCredential) async {
        guard let data = credential.identityToken, let token = String(data: data, encoding: .utf8) else {
            message = "A Apple não mandou o token de acesso."
            return
        }
        do {
            try await account.signIn(identityToken: token)
            await becameActive()
            if let link = pendingLink { await openLink(link) }
        } catch {
            show(error)
        }
    }

    /// A member link, from a universal link or pasted.
    func open(_ url: URL) async {
        guard let link = InviteLink.parse(url) else {
            message = "Este não é um link de equipe do tagvaa."
            return
        }
        pendingLink = link
        guard client.token != nil else { return }
        await openLink(link)
    }

    private func openLink(_ link: InviteLink) async {
        do {
            switch try await account.openLink(link) {
            case .restored(let s):
                pendingLink = nil
                await apply(s)
            case .refused:
                pendingLink = nil
                message = "Este link é de outra equipe; esta versão do app trabalha com uma equipe só."
            case .needsName:
                linkNeedsName = true
            }
        } catch {
            show(error)
        }
    }
}
