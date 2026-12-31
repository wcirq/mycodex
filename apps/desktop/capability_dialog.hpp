#pragma once

#include <QDialog>
#include <QJsonObject>

class BackendClient;
class QTableWidget;

class CapabilityDialog final : public QDialog {
public:
    explicit CapabilityDialog(BackendClient &backend, QWidget *parent = nullptr);
private:
    void addSource(const QJsonObject &source = {});
    void save();
    BackendClient &backend_;
    QTableWidget *table_ = nullptr;
    int revision_ = 0;
};
