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

// Draft edits stay local until the backend validates and saves the graph.
class WorkflowDesigner final : public QDialog {
public:
    explicit WorkflowDesigner(BackendClient &backend, QWidget *parent = nullptr, const QString &agentId = {});
    void previewInput(const QString &text, bool schedule = false, const QString &projectId = {});
    void reject() override;
private:
    struct Edit { QJsonObject graph; QString selection; };
    void reload();
    void loadCatalog();
    void choose(const QString &key, bool reveal = false);
    void preview(bool fit = false);
    void trial();
    void trialFinished(const QJsonObject &data);
    void inspect();
    void nodeFields(QVBoxLayout *layout);
    void edgeFields(QVBoxLayout *layout);
    void stageFields(QVBoxLayout *layout);
    void editCapabilities();
    void updateEffective();
    void updateActions();
    void change(QJsonObject next, const QString &mergeKey = {});
    void replace(QJsonObject next, const QString &selected, bool fit = false);
    void history(bool back);
    void field(const QString &key, const QJsonValue &value);
    void add(const QString &type);
    void remove();
    void link(const QString &from, const QString &port, const QString &to);
    void useTemplate(const QString &preset);
    void save();
    bool discard();

    BackendClient &backend_;
    QJsonObject draft_, saved_, catalog_, plan_;
    QJsonArray providers_;
    QList<Edit> undo_, redo_;
    QString selection_, mergeKey_, stage_="route";
    QString trialId_, trialNode_;
    quint64 generation_=0, trialGeneration_=0;
    WorkflowCanvas *canvas_;
    QScrollArea *inspector_;
    QComboBox *trigger_;
    QLineEdit *example_;
    QLabel *summary_, *version_, *legacyNotice_, *effective_ = nullptr;
    QPushButton *save_, *trial_, *undoButton_, *redoButton_, *removeButton_;
    QTimer *debounce_;
    bool valid_=false;
};
