#include "model_connection_dialog.hpp"
#include "backend_client.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QUrl>
#include <QVBoxLayout>

namespace {
const QList<QPair<QString, QString>> platforms{
    {"zhizengzeng", "智增增聚合平台"}, {"aggregator", "其他聚合平台"},
    {"direct", "厂商直连"}, {"ollama", "本地 Ollama"}, {"custom", "自定义平台"}};
const QString zzzUrl = "https://api.zhizengzeng.com/v1";
const QString zzzRef = "zhizengzeng:default";

QComboBox *combo(const char *id) {
    auto *box = new QComboBox;
    box->setObjectName(id);
    box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    box->setMinimumContentsLength(8);
    box->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    return box;
}
QLineEdit *field(const char *id, const QString &value, const QString &placeholder = {}) {
    auto *edit = new QLineEdit(value);
    edit->setObjectName(id);
    edit->setPlaceholderText(placeholder);
    return edit;
}
QLabel *description(const QString &text) {
    auto *label = new QLabel(text);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    return label;
}
QWidget *row(std::initializer_list<QWidget *> items) {
    auto *panel = new QWidget;
    auto *layout = new QHBoxLayout(panel);
    layout->setContentsMargins(0,0,0,0);
    layout->setSpacing(10);
    for (auto *item : items) layout->addWidget(item);
    return panel;
}
QString slotOf(const QJsonObject &p) {
    const auto slot = p.value("credentialRef").toString();
    return slot.isEmpty() ? p.value("id").toString() : slot;
}
QString origin(const QUrl &url) {
    return url.adjusted(QUrl::RemoveUserInfo | QUrl::RemovePath | QUrl::RemoveQuery | QUrl::RemoveFragment).toString();
}
}

namespace ModelUi {
QString platformId(const QJsonObject &provider) {
    if (provider.isEmpty()) return "zhizengzeng";
    const auto id=provider.value("platformId").toString();
    // Older databases assigned "custom" to the built-in local Ollama row.
    if (provider.value("kind")=="ollama"
        && (id.isEmpty() || (id=="custom" && provider.value("id")=="ollama-local")))
        return "ollama";
    return id.isEmpty() ? "custom" : id;
}
QString platformName(const QString &id) {
    for (const auto &[value, name] : platforms) if (value == id) return name;
    return id.isEmpty() ? "自定义平台" : id;
}
QString inputs(const QJsonArray &modes) {
    QStringList text{"文本"};
    if (modes.contains("image")) text << "图片";
    if (modes.contains("video")) text << "视频";
    return text.join(" · ");
}
QString keySourceName(const QString &source) {
    if (source=="environment") return "环境变量";
    if (source=="session") return "本次运行";
    if (source=="saved") return "系统凭据库";
    if (source=="local") return "本地连接";
    return "未设置";
}
void populateFilter(QComboBox *filter) {
    filter->addItem("全部模态", "all");
    filter->addItem("纯文本", "text");
    filter->addItem("多模态", "multi");
    filter->addItem("支持图片", "image");
    filter->addItem("支持视频", "video");
}
bool matches(const QJsonArray &modes, const QString &filter) {
    const bool multi = modes.contains("image") || modes.contains("video");
    if (filter=="text") return !multi;
    if (filter=="multi") return multi;
    return filter=="all" || modes.contains(filter);
}
}

ModelConnectionDialog::ModelConnectionDialog(BackendClient &backend, const QJsonObject &provider, QWidget *parent)
    : QDialog(parent), backend_(backend), original_(provider) {
    setObjectName("modelConnectionDialog");
    setWindowTitle(provider.isEmpty() ? "新增模型连接" : "编辑模型连接");
    resize(680, 704);
    setMinimumSize(490, 410);
    catalog_ = backend_.call("modelCatalog").value("result").toArray();
    providers_ = backend_.call("providers").value("result").toArray();

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(20,16,20,16);
    layout->setSpacing(12);
    auto *header = new QHBoxLayout;
    auto *heading = new QLabel(windowTitle());
    heading->setStyleSheet("font-size:19px;font-weight:650;");
    enabled_ = new QCheckBox("启用连接");
    enabled_->setObjectName("modelEnabled");
    enabled_->setChecked(provider.value("enabled").toBool(true));
    header->addWidget(heading,1);
    header->addWidget(enabled_);
    layout->addLayout(header);

    auto *scroll = new QScrollArea;
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    auto *body = new QWidget;
    scroll->setWidget(body);
    layout->addWidget(scroll,1);
    form_ = new QFormLayout(body);
    form_->setContentsMargins(0,2,10,6);
    form_->setHorizontalSpacing(18);
    form_->setVerticalSpacing(9);
    form_->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form_->setFormAlignment(Qt::AlignTop);
    form_->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    platform_ = combo("modelPlatform");
    for (const auto &[value, label] : platforms) platform_->addItem(label, value);
    const auto platform = ModelUi::platformId(provider);
    const int pos = platform_->findData(platform);
    platform_->setCurrentIndex(pos < 0 ? platform_->findData("custom") : pos);
    custom_ = field("modelCustomPlatform",pos < 0 ? platform : QString(), "自定义平台标识，可选");
    form_->addRow("接入方式",platform_);
    form_->addRow("平台标识",custom_);
    vendor_ = combo("modelVendor");
    modality_ = combo("modelModality");
    ModelUi::populateFilter(modality_);
    preset_ = combo("modelPreset");
    filters_ = row({vendor_,modality_});
    form_->addRow("筛选预设",filters_);
    form_->addRow("预置模型",preset_);

    const auto value = [&](const char *key){ return provider.value(key).toString(); };
    name_ = field("modelName", value("name"), "例如  团队编程助手");
    model_ = field("modelId", value("model"), "选择预置模型或填写服务商提供的 ID");
    for (const auto &v : catalog_) {
        const auto item = v.toObject();
        if (item.value("platformId")==platform && item.value("model")==value("model")) {
            previousDefaultName_ = item.value("vendor").toString() + " · " + value("model");
            break;
        }
    }
    url_ = field("modelUrl", value("url"));
    protocol_ = combo("modelProtocol");
    protocol_->addItem("OpenAI 兼容", "openai");
    protocol_->addItem("Anthropic Messages", "anthropic");
    protocol_->addItem("Ollama", "ollama");
    protocol_->setCurrentIndex(qMax(0, protocol_->findData(value("kind"))));
    form_->addRow("连接名称",name_);
    form_->addRow("模型 ID",model_);
    form_->addRow("请求协议",protocol_);
    form_->addRow("API 地址",url_);
    image_ = new QCheckBox("图片");
    image_->setObjectName("modelImageInput");
    video_ = new QCheckBox("视频");
    video_->setObjectName("modelVideoInput");
    image_->setChecked(provider.value("modalities").toArray().contains("image"));
    video_->setChecked(provider.value("modalities").toArray().contains("video"));
    inputNote_ = description("");
    inputNote_->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Preferred);
    form_->addRow("输入能力",row({new QLabel("文本"),image_,video_,inputNote_}));

    auto *section = new QLabel("身份验证");
    section->setStyleSheet("font-size:15px;font-weight:650;padding-top:6px;");
    form_->addRow(section);
    ref_ = combo("modelCredentialRef");
    ref_->setEditable(true);
    ref_->setInsertPolicy(QComboBox::NoInsert);
    ref_->lineEdit()->setClearButtonEnabled(true);
    ref_->lineEdit()->setStyleSheet("border:0;padding:0;background:transparent;");
    ref_->lineEdit()->setPlaceholderText("留空仅供此连接使用，同名密钥槽可共享 API 密钥");
    ref_->setEditText(slotOf(provider)==value("id") ? QString() : value("credentialRef"));
    form_->addRow("共享密钥槽",ref_);
    key_ = field("modelKey", {}, "留空保留原密钥或复用同槽密钥");
    key_->setEchoMode(QLineEdit::Password);
    key_->setInputMethodHints(Qt::ImhHiddenText | Qt::ImhNoPredictiveText);
    form_->addRow("API 密钥",key_);
    persist_ = new QCheckBox("将新密钥保存至系统凭据库");
    persist_->setObjectName("modelRememberKey");
    persist_->setChecked(true);
    persist_->setToolTip("取消勾选时，新密钥仅在本次后端运行期间生效。");
    clear_ = new QPushButton("清除已存密钥");
    clear_->setObjectName("clearModelKeyButton");
    clear_->setAutoDefault(false);
    form_->addRow("",row({persist_,clear_}));
    keyEnv_ = field("modelKeyEnv", value("keyEnv"), "可选，填写变量名，例如 TEAM_API_KEY");
    form_->addRow("环境变量",keyEnv_);
    keyNote_ = description("");
    keyNote_->setObjectName("modelCredentialStatus");
    form_->addRow("",keyNote_);

    auto *buttons = new QHBoxLayout;
    auto *cancel = new QPushButton("取消");
    auto *saveOnly = new QPushButton("仅保存");
    saveOnly->setObjectName("saveModelButton");
    saveTest_ = new QPushButton("保存并测试");
    saveTest_->setObjectName("saveAndTestModelButton");
    saveTest_->setProperty("primary",true);
    saveTest_->setEnabled(enabled());
    saveOnly->setDefault(true);
    buttons->addWidget(description("测试会向模型发送一条短消息，可能计费。"),1);
    buttons->addWidget(cancel);
    buttons->addWidget(saveOnly);
    buttons->addWidget(saveTest_);
    layout->addLayout(buttons);

    connect(cancel,&QPushButton::clicked,this,&QDialog::reject);
    connect(saveOnly,&QPushButton::clicked,this,[this]{save(false);});
    connect(saveTest_,&QPushButton::clicked,this,[this]{save(true);});
    connect(enabled_,&QCheckBox::toggled,saveTest_,&QPushButton::setEnabled);
    connect(platform_,&QComboBox::currentIndexChanged,this,[this]{updatePlatform(true);});
    connect(protocol_,&QComboBox::currentIndexChanged,this,[this]{updateProtocol();});
    connect(vendor_,&QComboBox::currentIndexChanged,this,[this]{updatePresets();});
    connect(modality_,&QComboBox::currentIndexChanged,this,[this]{updatePresets();});
    connect(preset_,&QComboBox::currentIndexChanged,this,&ModelConnectionDialog::applyPreset);
    connect(model_,&QLineEdit::textEdited,this,[this]{updatePresets();});
    connect(ref_,&QComboBox::currentTextChanged,this,[this]{updateCredentials();});
    connect(clear_,&QPushButton::clicked,this,&ModelConnectionDialog::clearKey);
    if (!provider.isEmpty())
        keySource_=backend_.call("keySource",{{"providerId",value("id")}}).value("result").toString();
    updatePlatform(provider.isEmpty());
}

bool ModelConnectionDialog::enabled() const { return enabled_->isChecked(); }

void ModelConnectionDialog::updatePlatform(bool reset) {
    const auto id = platform_->currentData().toString();
    form_->setRowVisible(custom_, id=="custom");
    const QSignalBlocker vendorGuard(vendor_), refGuard(ref_);
    vendor_->clear();
    vendor_->addItem("全部厂商", "");
    for (const auto &v : catalog_) {
        const auto entry = v.toObject();
        if (entry.value("platformId") != id) continue;
        const auto vendor = entry.value("vendor").toString();
        if (vendor_->findData(vendor)<0) vendor_->addItem(vendor,vendor);
    }
    const bool presets = vendor_->count()>1;
    form_->setRowVisible(filters_,presets);
    form_->setRowVisible(preset_,presets);
    const auto ref = ref_->currentText();
    ref_->clear();
    if (id=="zhizengzeng") ref_->addItem(zzzRef);
    for (const auto &v : providers_) {
        const auto p = v.toObject();
        const auto slot = slotOf(p);
        if (ModelUi::platformId(p)==id && !slot.isEmpty() && slot!=p.value("id").toString()
                && ref_->findText(slot)<0) ref_->addItem(slot);
    }
    ref_->setCurrentIndex(-1);
    if (reset) {
        // Clear credentials on a platform switch. Do not silently reuse a key with a new host.
        key_->clear();
        keyEnv_->clear();
        ref_->setEditText(id=="zhizengzeng" ? zzzRef : QString());
        url_->setText(id=="zhizengzeng" ? zzzUrl : id=="ollama" ? "http://127.0.0.1:11434" : QString());
        protocol_->setCurrentIndex(id=="ollama" ? protocol_->findData("ollama") : 0);
        image_->setChecked(false);
        video_->setChecked(false);
        modality_->setCurrentIndex(0);
    } else ref_->setEditText(ref);
    protocol_->setEnabled(id!="ollama" || protocol_->currentData().toString()!="ollama");
    updateProtocol();
    updatePresets();
    updateCredentials();
}

void ModelConnectionDialog::updateProtocol() {
    const auto kind = protocol_->currentData().toString();
    const bool local = kind=="ollama", openai = kind=="openai";
    url_->setPlaceholderText(local ? "http://127.0.0.1:11434" :
        openai ? "https://api.example.com/v1 或完整聊天端点" : "https://api.anthropic.com");
    image_->setEnabled(!local);
    video_->setEnabled(openai);
    inputNote_->setText(local ? "此适配器仅支持文本" : openai ? "按实际模型能力勾选" : "此协议不支持视频");
    if (local) image_->setChecked(false);
    if (!openai) video_->setChecked(false);
}

void ModelConnectionDialog::updatePresets() {
    const QSignalBlocker guard(preset_);
    preset_->clear();
    preset_->addItem("从预置目录选择或手动填写", QJsonObject{});
    const QString vendor = vendor_->currentData().toString();
    for (const auto &v : catalog_) {
        const auto item = v.toObject();
        if (item.value("platformId")!=platform_->currentData().toString()) continue;
        if (!vendor.isEmpty() && vendor!=item.value("vendor").toString()) continue;
        const auto modes = item.value("modalities").toArray();
        if (!ModelUi::matches(modes,modality_->currentData().toString())) continue;
        const QString model = item.value("model").toString();
        preset_->addItem(item.value("vendor").toString()+"  ·  "+model+"    /    "+ModelUi::inputs(modes),item);
        if (model==model_->text().trimmed()) preset_->setCurrentIndex(preset_->count()-1);
    }
    if (preset_->count()==1) preset_->setItemText(0,"无匹配预设，可修改筛选或手动填写");
}

void ModelConnectionDialog::applyPreset(int index) {
    const auto item = preset_->itemData(index).toJsonObject();
    if (item.isEmpty()) return;
    const QString model = item.value("model").toString();
    if (name_->text().trimmed().isEmpty() || name_->text()==previousDefaultName_) {
        previousDefaultName_=item.value("vendor").toString()+" · "+model;
        name_->setText(previousDefaultName_);
    }
    model_->setText(model);
    protocol_->setCurrentIndex(protocol_->findData(item.value("kind").toString()));
    if (url_->text().trimmed().isEmpty()) url_->setText(item.value("url").toString());
    const auto modes = item.value("modalities").toArray();
    image_->setChecked(image_->isEnabled() && modes.contains("image"));
    video_->setChecked(video_->isEnabled() && modes.contains("video"));
}

void ModelConnectionDialog::updateCredentials() {
    const QString id = original_.value("id").toString();
    const QString ref = ref_->currentText().trimmed().isEmpty() ? id : ref_->currentText().trimmed();
    const bool originalSlot = !id.isEmpty() && slotOf(original_)==ref;
    clear_->setEnabled(originalSlot && (keySource_=="session" || keySource_=="saved"));
    int linked = 0;
    for (const auto &v : providers_) {
        const auto p = v.toObject();
        if (p.value("id")!=id && slotOf(p)==ref) ++linked;
    }
    QStringList notes;
    if (originalSlot) notes << ("当前来源  "+ModelUi::keySourceName(keySource_));
    if (linked) notes << QString("与 %1 个其他连接共用此槽，修改或清除密钥会同时生效。").arg(linked);
    else if (ref.isEmpty() || id==ref) notes << "此连接独享密钥。";
    else notes << "相同槽名可复用密钥，槽名中请勿填写密钥。";
    keyNote_->setText(notes.join("  ·  "));
}

void ModelConnectionDialog::clearKey() {
    const auto id = original_.value("id");
    if (!clear_->isEnabled() || QMessageBox::question(this, "清除密钥",
        "立即清除此连接及同槽连接的系统凭据和临时密钥？已有环境变量继续生效。取消编辑无法恢复密钥。",
        QMessageBox::Yes|QMessageBox::No, QMessageBox::No)!=QMessageBox::Yes) return;
    const auto result = backend_.call("clearProviderKey",{{"providerId",id}});
    if (!result.value("ok").toBool()) {
        QMessageBox::warning(this,"无法清除密钥",result.value("error").toString());
        return;
    }
    key_->clear();
    keySource_ = backend_.call("keySource",{{"providerId",id}}).value("result").toString();
    updateCredentials();
}

void ModelConnectionDialog::save(bool test) {
    const auto model = model_->text().trimmed();
    if (model.isEmpty()) {
        QMessageBox::warning(this,"缺少模型 ID","请选择预置模型或填写准确的模型 ID。");
        model_->setFocus();
        return;
    }
    const QUrl url(url_->text().trimmed());
    if (!url.isValid() || url.host().isEmpty() || (url.scheme()!="http" && url.scheme()!="https") || !url.userInfo().isEmpty()) {
        QMessageBox::warning(this,"请检查 API 地址","请填写 HTTP 或 HTTPS 地址，密钥请填入独立的 API 密钥栏。");
        url_->setFocus();
        return;
    }
    const QString ref = ref_->currentText().trimmed();
    const QString id = original_.value("id").toString();
    const QString slot = ref.isEmpty() ? id : ref;
    QStringList warnings;
    bool crossOrigin = slot==zzzRef && origin(url)!=origin(QUrl(zzzUrl));
    int linked = 0;
    for (const auto &v : providers_) {
        const auto p = v.toObject();
        if (slotOf(p)!=slot) continue;
        if (p.value("id")!=id) ++linked;
        if (origin(QUrl(p.value("url").toString()))!=origin(url)) crossOrigin=true;
    }
    if (crossOrigin && (origin(QUrl(original_.value("url").toString()))!=origin(url) || slot!=slotOf(original_) || !key_->text().isEmpty()))
        warnings << QString("密钥槽将用于不同的服务地址，请确认信任 %1。若要使用独立密钥，请修改密钥槽名称。").arg(origin(url));
    if (linked && !key_->text().isEmpty()) warnings << QString("输入的新密钥也将用于同槽的另外 %1 个连接。").arg(linked);
    if (!warnings.isEmpty() && QMessageBox::question(this,"确认密钥使用范围",warnings.join("\n")+"\n继续保存？",
            QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes) return;

    QString platform = platform_->currentData().toString();
    if (platform=="custom" && !custom_->text().trimmed().isEmpty()) platform = custom_->text().trimmed();
    QJsonArray modes{"text"};
    if (image_->isChecked()) modes.append("image");
    if (video_->isChecked()) modes.append("video");
    QJsonObject item{{"id",id},{"name",name_->text().trimmed().isEmpty() ? model : name_->text().trimmed()},
        {"kind",protocol_->currentData().toString()},{"model",model},{"url",url_->text().trimmed()},
        {"modalities",modes},{"enabled",enabled()},{"platformId",platform},{"credentialRef",ref},
        {"keyEnv",keyEnv_->text().trimmed()}};
    const auto result = backend_.call("saveProvider",{{"provider",item}});
    if (!result.value("ok").toBool()) {
        QMessageBox::warning(this,"模型配置无效",result.value("error").toString());
        return;
    }
    // A failed credential write must leave the form open and retry the same row.
    savedId_ = result.value("result").toString();
    item.insert("id",savedId_);
    original_ = item;
    if (!key_->text().isEmpty()) {
        const auto saved = backend_.call("setProviderKey",{{"providerId",savedId_},{"key",key_->text()},{"persist",persist_->isChecked()}});
        if (!saved.value("ok").toBool()) {
            keySource_ = backend_.call("keySource",{{"providerId",savedId_}}).value("result").toString();
            updateCredentials();
            QMessageBox::warning(this,"连接已保存，密钥未更新",saved.value("error").toString()
                +"\n请重试，或取消勾选保存至系统凭据库，仅在本次运行中使用新密钥。");
            return;
        }
    }
    test_ = test && enabled();
    accept();
}
