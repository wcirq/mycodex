#pragma once

#include <QDialog>
#include <QJsonArray>
#include <QJsonObject>

class BackendClient;
class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;

namespace ModelUi {
QString platformId(const QJsonObject &provider);
QString platformName(const QString &id);
QString inputs(const QJsonArray &modes);
QString keySourceName(const QString &source);
void populateFilter(QComboBox *filter);
bool matches(const QJsonArray &modes, const QString &filter);
}

// The platform selects defaults and catalog entries. The protocol determines
// the wire format. Only references to credentials belong to provider records.
class ModelConnectionDialog final : public QDialog {
public:
    ModelConnectionDialog(BackendClient &backend, const QJsonObject &provider, QWidget *parent);
    QString savedId() const { return savedId_; }
    bool shouldTest() const { return test_; }
    bool enabled() const;
private:
    void updatePlatform(bool reset);
    void updateProtocol();
    void updatePresets();
    void applyPreset(int index);
    void updateCredentials();
    void clearKey();
    void save(bool test);

    BackendClient &backend_;
    QJsonArray catalog_, providers_;
    QJsonObject original_;
    QString savedId_, keySource_, previousDefaultName_;
    bool test_ = false;
    QFormLayout *form_;
    QComboBox *platform_, *vendor_, *modality_, *preset_, *protocol_, *ref_;
    QLineEdit *name_, *model_, *url_, *key_, *keyEnv_, *custom_;
    QCheckBox *image_, *video_, *persist_, *enabled_;
    QPushButton *clear_, *saveTest_;
    QLabel *keyNote_, *inputNote_;
    QWidget *filters_;
};
