import AuthenticationServices
import SwiftUI

struct SignInView: View {
    @EnvironmentObject var model: AppModel

    var body: some View {
        VStack(spacing: 20) {
            Spacer()
            Text("tagvaa").font(.largeTitle.bold())
            Text("Copia os treinos gravados pelo Tag preso ao barco e mostra para a sua equipe.")
                .multilineTextAlignment(.center)
            Text("Trajeto, velocidade e ritmo de cada saída, e um arquivo FIT para outros apps.")
                .multilineTextAlignment(.center)
                .foregroundStyle(.secondary)
            if let url = model.privacyURL {
                Link("Política de privacidade", destination: url)
            }
            Spacer()
            SignInWithAppleButton(.signIn) { request in
                request.requestedScopes = []
            } onCompletion: { result in
                switch result {
                case .success(let auth):
                    if let credential = auth.credential as? ASAuthorizationAppleIDCredential {
                        Task { await model.signIn(credential) }
                    }
                case .failure(let error):
                    if (error as? ASAuthorizationError)?.code != .canceled { model.show(error) }
                }
            }
            .frame(height: 50)
        }
        .padding(24)
    }
}
