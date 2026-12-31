#include "backend_client.hpp"
#include "mainwindow.hpp"

#include <QApplication>
#include <QMessageBox>
#include <QPushButton>

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QApplication::setOrganizationName("Workbench");
    QApplication::setApplicationName("Workbench Desktop");
    const QStringList arguments = app.arguments();
    QString dataDirectory;
    const int dataIndex = arguments.indexOf("--data");
    if (dataIndex >= 0 && dataIndex + 1 < arguments.size()) dataDirectory = arguments.at(dataIndex + 1);
    const int socketIndex = arguments.indexOf("--socket");
    const QString socketName = socketIndex >= 0 && socketIndex + 1 < arguments.size()
        ? arguments.at(socketIndex + 1) : QString();
    if (socketIndex >= 0 && socketName.isEmpty()) {
        QMessageBox::critical(nullptr, "无法启动编程工作台", "--socket 需要指定本机后端名称");
        return 2;
    }
    if (!socketName.isEmpty() && dataIndex >= 0) {
        QMessageBox::critical(nullptr, "无法启动编程工作台", "连接现有后端时请在启动 workbenchd 时指定 --data");
        return 2;
    }
    BackendClient backend;
    while (!(socketName.isEmpty() ? backend.start(dataDirectory) : backend.connectTo(socketName))) {
        QMessageBox dialog(QMessageBox::Warning, "无法启动编程工作台", backend.lastError(),
                           QMessageBox::NoButton);
        dialog.addButton("重试", QMessageBox::AcceptRole);
        auto *exitButton = dialog.addButton("退出", QMessageBox::RejectRole);
        dialog.exec();
        if (dialog.clickedButton() == exitButton) return 1;
    }
    MainWindow window(backend);
    window.show();
    return app.exec();
}
