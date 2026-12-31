#pragma once

#include <QDialog>
#include <QJsonObject>

class BackendClient;
class QTableWidget;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;

class CapabilityDialog final : public QDialog {
public:
    explicit CapabilityDialog(BackendClient &backend, QWidget *parent = nullptr, bool fromWorkflow = false);
    void reject() override;
private:
    bool reload();
    bool save();
    bool confirmPending();
    QJsonObject draft() const;
    void updateStatus();
    void editSource(bool create);
    void setSource(int row, const QJsonObject &source);
    int selectedSource() const;
    void toggleSource();
    void deleteSource();
    void applyFilter();
    void updateSelection();
    void refreshModels();
    void editModel(bool create);
    void toggleModel();
    void deleteModel();
    void refreshAgents();
    void openWorkflow();
    QStringList references(const QString &tool, bool includeInherited) const;
    BackendClient &backend_;
    QTableWidget *table_ = nullptr;
    QTableWidget *models_ = nullptr;
    QTableWidget *agents_ = nullptr;
    QTableWidget *builtins_ = nullptr;
    QComboBox *filter_ = nullptr;
    QLineEdit *search_ = nullptr;
    QLabel *summary_ = nullptr;
    QLabel *detail_ = nullptr;
    QLabel *status_ = nullptr;
    QPushButton *edit_ = nullptr;
    QPushButton *toggle_ = nullptr;
    QPushButton *remove_ = nullptr;
    QPushButton *save_ = nullptr;
    QJsonObject workflow_;
    QJsonObject baseline_;
    int revision_ = -1;
};
