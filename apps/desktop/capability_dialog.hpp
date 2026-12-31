#pragma once

#include <QDialog>
#include <QJsonObject>

class BackendClient;
class QTableWidget;
class QComboBox;

class CapabilityDialog final : public QDialog {
public:
    explicit CapabilityDialog(BackendClient &backend, QWidget *parent = nullptr);
private:
    void addSource(const QJsonObject &source = {});
    void save();
    void applyFilter();
    void refreshModels();
    void editModel(bool create);
    void toggleModel();
    void deleteModel();
    void refreshAgents();
    void toggleAgent();
    BackendClient &backend_;
    QTableWidget *table_ = nullptr;
    QTableWidget *models_ = nullptr;
    QTableWidget *agents_ = nullptr;
    QTableWidget *builtins_ = nullptr;
    QComboBox *filter_ = nullptr;
    int revision_ = 0;
};
