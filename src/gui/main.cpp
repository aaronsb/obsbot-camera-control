#include <QApplication>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QStandardPaths>
#include "MainWindow.h"
#include <clocale>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);

    // Config.cpp parses decimals with std::stod, which follows LC_NUMERIC.
    // QApplication sets the locale from the environment, so a comma-decimal
    // locale would misread "0.65" as 0. Keep numbers in the C locale.
    std::setlocale(LC_NUMERIC, "C");

    const QString runtimeDir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (runtimeDir.isEmpty()) {
        qCritical("No runtime directory available for OBSBOT Control");
        return 1;
    }

    // Serialize startup so simultaneous launches cannot remove each other's socket.
    const QString socketPath = runtimeDir + "/obsbot-gui.sock";
    QLockFile startupLock(runtimeDir + "/obsbot-gui.lock");
    if (!startupLock.tryLock(3000)) {
        qCritical("Could not acquire the OBSBOT Control startup lock");
        return 1;
    }

    QLocalSocket existing;
    existing.connectToServer(socketPath);
    if (existing.waitForConnected(1000)) {
        return 0;
    }

    // A crashed instance can leave a socket file behind.
    if (existing.error() == QLocalSocket::ConnectionRefusedError) {
        QLocalServer::removeServer(socketPath);
    }
    QLocalServer server;
    if (!server.listen(socketPath)) {
        qCritical() << "Cannot listen for OBSBOT Control launches:" << server.errorString();
        return 1;
    }
    startupLock.unlock();

    MainWindow window;
    auto handleLaunch = [&]() {
        while (auto *client = server.nextPendingConnection()) {
            client->deleteLater();
        }
        window.showAndActivate();
    };
    QObject::connect(&server, &QLocalServer::newConnection, &window, handleLaunch);

    // A configuration dialog may have processed connections during construction.
    if (server.hasPendingConnections()) {
        handleLaunch();
    } else if (!window.isStartingMinimized()) {
        window.show();
    }

    return app.exec();
}
