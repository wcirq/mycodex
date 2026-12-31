#pragma once

#include <QDialog>
#include <QJsonArray>
#include <QJsonObject>

class BackendClient;
class WorkflowCanvas;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QTimer;
class QVBoxLayout;

class WorkflowDesigner final : public QDialog {
public:
    explicit WorkflowDesigner(BackendClient &backend, QWidget *parent = nullptr, const QString &agentId = {});
    void previewInput(const QString &text, bool schedule = false, const QString &projectId = {});
    void reject() override;
private:
    void reload();
    void loadCatalog();
    void choose(const QString &id);
    void resolve(bool match = false);
    void inspect();
    void updateEffective();
    void routeFields(QVBoxLayout *layout);
    void agentFields(QVBoxLayout *layout);
    void stepFields(QVBoxLayout *layout);
    void editSelection(bool agents);
    void setField(const QString &key, const QJsonValue &value);
    QJsonObject selected() const;
    void arrange(bool branch, int direction);
    void replaceAgents(const QJsonArray &agents);
    void add(bool branch);
    void useTemplate();
    void changed();
    void save();
    bool discard();
    BackendClient &backend_;
    QJsonObject draft_, saved_, catalog_, plan_;
    QJsonArray providers_;
    QString routeId_, agentId_, selection_;
    WorkflowCanvas *canvas_;
    QScrollArea *inspector_;
    QComboBox *trigger_, *agents_;
    QLineEdit *example_;
    QLabel *summary_, *version_, *legacyNotice_, *effective_ = nullptr;
    QPushButton *save_, *examples_;
    QTimer *debounce_;
};
