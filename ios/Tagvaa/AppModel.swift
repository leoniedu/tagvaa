import AuthenticationServices
import Foundation
import TagvaaCore

/// The app's state for the whole process: the account, the team and, once ready, sync.
@MainActor
final class AppModel: ObservableObject {
    static let shared = AppModel()

    @Published var state: TeamState = .signedOut
    /// A member link waiting for sign-in, or for the person's name.
    @Published var pendingLink: InviteLink?
    @Published var linkNeedsName = false
    @Published var message: String?

    let client: ServiceClient
    let account: Account
    let privacyURL: URL?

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

    /// Each return to the foreground.
    func becameActive() async {
        do {
            state = try await account.refresh()
        } catch {
            show(error)
        }
    }

    /// Leaving the foreground.
    func resignedActive() {}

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
                state = s
                pendingLink = nil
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
