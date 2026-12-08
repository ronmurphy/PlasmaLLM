// Switching the model and effort at a compaction (TASKLIST item 68, the
// user's sketch B): the agent suggests another model for what's next with
// compact_after_turn's `model`, `effort` and `why`; a card in the chat asks
// the user (compact now and switch, switch at the next compaction, or keep);
// once approved, the switch is made when the turn with the next compaction
// ends, before the next prompt. A compaction starts the prompt cache over
// anyway, so switching then costs only the summary's read; in the middle of a
// long chat it would read the whole chat again at full price. Claude's adapter
// takes both through session/set_config_option, from the next request: the
// model first, since the effort's choices depend on it.

#include "agentsession.h"
#include "chatmemory.h"
#include "chatmodel.h"
#include "mcpserver.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QTime>
#include <QTimer>
#include <QVariantMap>

using namespace Qt::StringLiterals;

namespace
{
// Levels a model may offer though the one running now doesn't.
const QStringList KnownEfforts{u"low"_s, u"medium"_s, u"high"_s, u"xhigh"_s, u"max"_s};

// The select option of this category (model, thought_level), or {}.
QJsonObject optionOf(const QJsonArray &options, const QString &category)
{
    for (const QJsonValue &value : options) {
        const QJsonObject option = value.toObject();
        if (option.value(u"category").toString() == category && option.value(u"type").toString() == u"select"_s) {
            return option;
        }
    }
    return {};
}

// Its choices, groups opened.
QList<QJsonObject> choicesOf(const QJsonObject &option)
{
    QList<QJsonObject> choices;
    for (const QJsonValue &value : option.value(u"options").toArray()) {
        const QJsonObject choice = value.toObject();
        if (choice.value(u"options").isArray()) {
            for (const QJsonValue &inner : choice.value(u"options").toArray()) {
                choices << inner.toObject();
            }
        } else {
            choices << choice;
        }
    }
    return choices;
}

QString nameOf(const QJsonObject &choice)
{
    const QString name = choice.value(u"name").toString();
    return name.isEmpty() ? choice.value(u"value").toString() : name;
}

// The choice `wanted` names: by its value or name in any case, else the one
// whose name or value has it in it ("sonnet" for "Sonnet 5.5"); {} when none
// or several do.
QJsonObject matchChoice(const QJsonObject &option, const QString &wanted)
{
    const QList<QJsonObject> choices = choicesOf(option);
    for (const QJsonObject &choice : choices) {
        if (choice.value(u"value").toString().compare(wanted, Qt::CaseInsensitive) == 0
            || nameOf(choice).compare(wanted, Qt::CaseInsensitive) == 0) {
            return choice;
        }
    }
    QJsonObject found;
    for (const QJsonObject &choice : choices) {
        if (choice.value(u"value").toString().contains(wanted, Qt::CaseInsensitive) || nameOf(choice).contains(wanted, Qt::CaseInsensitive)) {
            if (!found.isEmpty()) {
                return {};
            }
            found = choice;
        }
    }
    return found;
}

QString currentName(const QJsonObject &option)
{
    const QString current = option.value(u"currentValue").toString();
    for (const QJsonObject &choice : choicesOf(option)) {
        if (choice.value(u"value").toString() == current) {
            return nameOf(choice);
        }
    }
    return current;
}

bool offers(const QJsonObject &option, const QString &value)
{
    for (const QJsonObject &choice : choicesOf(option)) {
        if (choice.value(u"value").toString() == value) {
            return true;
        }
    }
    return false;
}

QStringList namesOf(const QJsonObject &option)
{
    QStringList names;
    for (const QJsonObject &choice : choicesOf(option)) {
        names << nameOf(choice);
    }
    return names;
}

QString label(const QString &model, const QString &effort)
{
    return effort.isEmpty() ? model : u"%1 at %2"_s.arg(model, effort);
}
}

QVariantMap AgentSession::pendingSwitch() const
{
    if (!m_modelSwitch || m_modelSwitch->card.isEmpty()
        || !QStringList{u"ask"_s, u"compacting"_s, u"waiting"_s, u"switching"_s}.contains(m_modelSwitch->state)) {
        return {};
    }
    return {{u"key"_s, m_modelSwitch->key},
            {u"state"_s, m_modelSwitch->state},
            {u"agent"_s, m_modelSwitch->card.value(u"agent").toString()},
            {u"target"_s, switchTarget()},
            {u"current"_s, m_modelSwitch->card.value(u"current").toString()},
            {u"why"_s, m_modelSwitch->card.value(u"why").toString()}};
}

QString AgentSession::switchTarget() const
{
    return m_modelSwitch ? label(m_modelSwitch->modelName, m_modelSwitch->effortName) : QString();
}

void AgentSession::suggestModelSwitch(int callId, const QJsonObject &arguments)
{
    const auto fail = [this, callId](const QString &text) {
        m_toolServer->reply(callId, McpServer::textResult(text, true));
    };
    const QString wantedModel = arguments.value(u"model").toString().trimmed();
    const QString wantedEffort = arguments.value(u"effort").toString().trimmed();
    const QJsonObject modelOption = optionOf(m_configOptionsJson, u"model"_s);
    const QJsonObject effortOption = optionOf(m_configOptionsJson, u"thought_level"_s);
    const QString currentModel = modelOption.value(u"currentValue").toString();
    const QString currentEffort = effortOption.value(u"currentValue").toString();

    ModelSwitch next;
    if (!wantedModel.isEmpty()) {
        if (modelOption.isEmpty()) {
            fail(u"This agent offers no choice of model here, so Plasma LLM can't switch it."_s);
            return;
        }
        const QJsonObject choice = matchChoice(modelOption, wantedModel);
        if (choice.isEmpty()) {
            fail(u"No single model called \"%1\" in the model menu. It has: %2."_s.arg(wantedModel, namesOf(modelOption).join(u", "_s)));
            return;
        }
        next.model = choice.value(u"value").toString();
        next.modelName = nameOf(choice);
    } else {
        next.model = currentModel;
        next.modelName = modelOption.isEmpty() ? modelName() : currentName(modelOption);
    }
    if (!wantedEffort.isEmpty()) {
        if (effortOption.isEmpty() && next.model == currentModel) {
            fail(u"This agent offers no choice of effort here, so Plasma LLM can't change it."_s);
            return;
        }
        const QJsonObject choice = matchChoice(effortOption, wantedEffort);
        if (!choice.isEmpty()) {
            next.effort = choice.value(u"value").toString();
            next.effortName = nameOf(choice);
        } else if (KnownEfforts.contains(wantedEffort.toLower())) {
            // Another model may offer it: checked once it runs.
            next.effort = wantedEffort.toLower();
            next.effortName = QLocale().toUpper(next.effort.left(1)) + next.effort.mid(1);
        } else {
            fail(u"No effort called \"%1\". This model offers: %2."_s.arg(wantedEffort, namesOf(effortOption).join(u", "_s)));
            return;
        }
    }
    if (next.model == currentModel && (next.effort.isEmpty() || next.effort == currentEffort)) {
        fail(u"That's already this chat's model and effort."_s);
        return;
    }
    next.instructions = arguments.value(u"instructions").toString();
    next.key = u"switch-%1"_s.arg(++m_switchCards);
    next.state = u"ask"_s;

    // A newer suggestion takes the place of one not yet done.
    if (m_modelSwitch && !m_modelSwitching) {
        setSwitchCard(u"replaced"_s, u"Replaced by a newer suggestion."_s);
    } else if (m_modelSwitching) {
        fail(u"A switch is being made right now; suggest again after it."_s);
        return;
    }
    m_modelSwitch = next;

    const QString current = label(modelOption.isEmpty() ? modelName() : currentName(modelOption),
                                  effortOption.isEmpty() ? QString() : currentName(effortOption));
    const QString why = arguments.value(u"why").toString().simplified().left(400);
    const QVariantMap details{{u"model"_s, next.modelName},
                              {u"effort"_s, next.effortName},
                              {u"target"_s, switchTarget()},
                              {u"current"_s, current},
                              {u"why"_s, why},
                              {u"tokens"_s, m_contextUsed}};
    m_chat->appendSwitch(next.key, agentName(), details);
    m_modelSwitch->card = QJsonObject::fromVariantMap(details);
    m_modelSwitch->card.insert(u"key"_s, next.key);
    m_modelSwitch->card.insert(u"agent"_s, agentName());
    publishSwitchCard();
    appendLog(u"The agent suggested switching to %1 after compacting"_s.arg(switchTarget()));
    m_toolServer->reply(callId,
                        McpServer::textResult(u"Suggested to the user: a card in the chat asks whether to compact now and switch to %1, to "
                                              "switch at the next compaction, or to keep %2. Nothing changes until they choose; carry on "
                                              "meanwhile. After a switch, your next message says so."_s
                                                  .arg(switchTarget(), current)));
}

bool AgentSession::answerModelSwitch(const QString &key, const QString &choice)
{
    // Asking: any answer; waiting: only its Cancel ("keep").
    if (!m_modelSwitch || m_modelSwitch->key != key || m_modelSwitching
        || !(m_modelSwitch->state == u"ask"_s || (m_modelSwitch->state == u"waiting"_s && choice == u"keep"_s))) {
        return false;
    }
    if (choice == u"keep"_s) {
        const QJsonObject modelOption = optionOf(m_configOptionsJson, u"model"_s);
        const QJsonObject effortOption = optionOf(m_configOptionsJson, u"thought_level"_s);
        const QString kept = label(modelOption.isEmpty() ? modelName() : currentName(modelOption),
                                   effortOption.isEmpty() ? QString() : currentName(effortOption));
        appendLog(u"The user kept %1 rather than switch to %2"_s.arg(kept, switchTarget()));
        setSwitchCard(u"kept"_s, u"Kept %1."_s.arg(kept));
        m_modelSwitch.reset();
    } else if (choice == u"now"_s || choice == u"later"_s) {
        m_modelSwitch->approved = true;
        appendLog(u"The user approved switching to %1 %2"_s.arg(switchTarget(),
                                                                choice == u"now"_s ? u"after compacting now"_s : u"at the next compaction"_s));
        if (choice == u"later"_s) {
            setSwitchCard(u"waiting"_s);
            return true;
        }
        // As compact_after_turn asks: when the turn ends, or now when it has.
        m_compactRequested = m_modelSwitch->instructions;
        setSwitchCard(u"compacting"_s);
        if (m_status == Ready) {
            QTimer::singleShot(0, this, &AgentSession::maybeCompact);
        }
    } else {
        return false;
    }
    return true;
}

void AgentSession::compactionSeen()
{
    if (!m_supportsSystemPrompt) {
        m_instructionsBackDue = true;
    }
    if (m_modelSwitch && m_modelSwitch->approved && !m_modelSwitching) {
        m_modelSwitch->armed = true;
        saveModelSwitch();
    }
}

void AgentSession::setSwitchCard(const QString &state, const QString &outcome)
{
    if (!m_modelSwitch) {
        return;
    }
    m_modelSwitch->state = state;
    m_modelSwitch->outcome = outcome;
    m_chat->setSwitchState(m_modelSwitch->key, state, outcome);
    publishSwitchCard();
}

void AgentSession::publishSwitchCard(bool add)
{
    if (!m_modelSwitch || m_sessionId.isEmpty() || m_modelSwitch->card.isEmpty()) {
        return;
    }
    saveModelSwitch();
    QJsonObject card = m_modelSwitch->card;
    card.insert(u"sessionId"_s, m_sessionId);
    card.insert(u"state"_s, m_modelSwitch->state);
    card.insert(u"outcome"_s, m_modelSwitch->outcome);
    // Kept in the history at its place, always with its latest state; added
    // once, when the card is (an entry gone from a trimmed log stays gone).
    const QJsonObject entry{{u"method"_s, u"_plasmallm/model_switch"_s}, {u"params"_s, card}};
    bool kept = false;
    for (qsizetype i = m_sessionLog.size() - 1; i >= 0 && !kept; --i) {
        const QJsonObject old = m_sessionLog.at(i).toObject();
        if (old.value(u"method").toString() == u"_plasmallm/model_switch"_s && old.value(u"params").toObject().value(u"key") == card.value(u"key")) {
            m_sessionLog[i] = entry;
            kept = true;
        }
    }
    if (!kept && (add || m_modelSwitch->state == u"ask"_s)) {
        m_sessionLog.append(entry);
    }
    Q_EMIT switchCardChanged(card);
    Q_EMIT pendingSwitchChanged();
}

namespace
{
const QStringList OpenStates{u"ask"_s, u"waiting"_s, u"compacting"_s, u"switching"_s};
QString savedName(const QString &sessionId)
{
    return u"modelSwitch:"_s + sessionId;
}
}

void AgentSession::saveModelSwitch()
{
    if (m_sessionId.isEmpty()) {
        return;
    }
    if (!m_modelSwitch || !OpenStates.contains(m_modelSwitch->state)) {
        ChatMemory::setFolderValue(effectiveCwd(), savedName(m_sessionId), QString());
        return;
    }
    const QJsonObject saved{{u"model"_s, m_modelSwitch->model},
                            {u"modelName"_s, m_modelSwitch->modelName},
                            {u"effort"_s, m_modelSwitch->effort},
                            {u"effortName"_s, m_modelSwitch->effortName},
                            {u"instructions"_s, m_modelSwitch->instructions},
                            {u"approved"_s, m_modelSwitch->approved},
                            {u"armed"_s, m_modelSwitch->armed},
                            {u"state"_s, m_modelSwitch->state},
                            {u"card"_s, m_modelSwitch->card}};
    ChatMemory::setFolderValue(effectiveCwd(), savedName(m_sessionId), QString::fromUtf8(QJsonDocument(saved).toJson(QJsonDocument::Compact)));
}

void AgentSession::restoreModelSwitch()
{
    if (m_modelSwitch || m_sessionId.isEmpty()) {
        return;
    }
    const QString cwd = effectiveCwd();
    const QJsonObject saved = QJsonDocument::fromJson(ChatMemory::folderValue(cwd, savedName(m_sessionId)).toUtf8()).object();
    if (saved.isEmpty()) {
        return;
    }
    const auto forget = [this, cwd] {
        ChatMemory::setFolderValue(cwd, savedName(m_sessionId), QString());
    };
    ModelSwitch restored;
    restored.model = saved.value(u"model").toString();
    restored.modelName = saved.value(u"modelName").toString();
    restored.effort = saved.value(u"effort").toString();
    restored.effortName = saved.value(u"effortName").toString();
    restored.instructions = saved.value(u"instructions").toString();
    restored.approved = saved.value(u"approved").toBool();
    restored.armed = saved.value(u"armed").toBool();
    restored.card = saved.value(u"card").toObject();
    const QString state = saved.value(u"state").toString();
    const QJsonObject modelOption = optionOf(m_configOptionsJson, u"model"_s);
    const QJsonObject effortOption = optionOf(m_configOptionsJson, u"thought_level"_s);
    // Already on it (chosen by hand meanwhile), or nothing usable: done with.
    if (restored.model.isEmpty() || restored.card.isEmpty() || !OpenStates.contains(state) || (state != u"ask"_s && !restored.approved)
        || (modelOption.value(u"currentValue").toString() == restored.model
            && (restored.effort.isEmpty() || effortOption.value(u"currentValue").toString() == restored.effort))) {
        forget();
        return;
    }
    // A key of this run's, and what runs now.
    restored.key = u"switch-%1"_s.arg(++m_switchCards);
    restored.card.insert(u"key"_s, restored.key);
    restored.card.insert(u"current"_s,
                         label(modelOption.isEmpty() ? modelName() : currentName(modelOption),
                               effortOption.isEmpty() ? QString() : currentName(effortOption)));
    // Compacted already (or switching when the app stopped): switch now.
    // Approved "now" and not yet compacted: compact now, as asked.
    if (state == u"switching"_s) {
        restored.armed = true;
    }
    restored.state = state == u"ask"_s ? state : (state == u"compacting"_s && !restored.armed ? state : u"waiting"_s);
    m_modelSwitch = restored;
    QVariantMap details = restored.card.toVariantMap();
    details.remove(u"key"_s);
    details.remove(u"agent"_s);
    m_chat->appendSwitch(restored.key, restored.card.value(u"agent").toString(), details);
    if (restored.state != u"ask"_s) {
        m_chat->setSwitchState(restored.key, restored.state, {});
    }
    publishSwitchCard(true);
    appendLog(u"Kept from before: the suggested switch to %1 (%2)"_s.arg(switchTarget(), restored.state));
    if (restored.armed) {
        runModelSwitch();
    } else if (restored.state == u"compacting"_s) {
        m_compactRequested = restored.instructions;
        QTimer::singleShot(0, this, &AgentSession::maybeCompact);
    }
}

void AgentSession::runModelSwitch()
{
    if (!m_modelSwitch || m_modelSwitching || m_sessionId.isEmpty()) {
        return;
    }
    m_modelSwitching = true;
    setSwitchCard(u"switching"_s);
    const ModelSwitch target = *m_modelSwitch;
    const QString done = u"Switched to %1 after compacting, as you approved (%2)."_s.arg(
        label(target.modelName, target.effortName), QLocale().toString(QTime::currentTime(), QLocale::ShortFormat));

    // Then the effort, from the options the new model brings.
    const auto setEffort = [this, target, done](const QJsonArray &options, const QString &error) {
        if (!error.isEmpty()) {
            finishModelSwitch(u"Couldn't switch to %1: %2"_s.arg(target.modelName, error), false);
            return;
        }
        const QJsonObject effortOption = optionOf(options.isEmpty() ? m_configOptionsJson : options, u"thought_level"_s);
        if (target.effort.isEmpty() || effortOption.value(u"currentValue").toString() == target.effort) {
            finishModelSwitch(done, true);
            return;
        }
        if (effortOption.isEmpty() || !offers(effortOption, target.effort)) {
            finishModelSwitch(u"Switched to %1 after compacting, as you approved; it has no %2 effort, so it runs at its own (%3)."_s.arg(
                                  target.modelName, target.effortName, effortOption.isEmpty() ? u"none to choose"_s : currentName(effortOption)),
                              true);
            return;
        }
        changeConfigOption(
            effortOption.value(u"id").toString(),
            target.effort,
            [this, target, done](const QJsonArray &, const QString &error) {
                finishModelSwitch(error.isEmpty() ? done : u"Switched to %1, but couldn't set the effort: %2"_s.arg(target.modelName, error),
                                  true);
            },
            false);
    };
    const QJsonObject modelOption = optionOf(m_configOptionsJson, u"model"_s);
    if (modelOption.isEmpty() || modelOption.value(u"currentValue").toString() == target.model) {
        setEffort({}, {});
    } else {
        changeConfigOption(modelOption.value(u"id").toString(), target.model, setEffort, false);
    }
}

void AgentSession::finishModelSwitch(const QString &outcome, bool switched)
{
    m_modelSwitching = false;
    if (m_modelSwitch) {
        appendLog(outcome);
        setSwitchCard(switched ? u"done"_s : u"failed"_s, outcome);
        if (switched) {
            const QJsonObject modelOption = optionOf(m_configOptionsJson, u"model"_s);
            const QJsonObject effortOption = optionOf(m_configOptionsJson, u"thought_level"_s);
            m_switchNews = u"<system-reminder>\nFrom Plasma LLM, sent automatically, not the user's message: after the compaction, this "
                           "chat switched to %1, as you suggested and the user approved.\n</system-reminder>"_s
                               .arg(label(modelOption.isEmpty() ? m_modelSwitch->modelName : currentName(modelOption),
                                          effortOption.isEmpty() ? QString() : currentName(effortOption)));
        }
        m_modelSwitch.reset();
    }
    // A prompt that came meanwhile goes now, on the new model.
    if (const std::function<void()> next = std::exchange(m_afterSwitch, nullptr)) {
        next();
    }
}
