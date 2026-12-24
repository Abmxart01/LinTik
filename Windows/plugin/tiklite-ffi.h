#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void tiklite_free_str(char *ptr);
char *tiklite_init(const char *profile_path);
char *tiklite_get_profile(void);
char *tiklite_save_credential(const char *credential);
char *tiklite_save_draft(const char *title, const char *category_title, const char *category_id,
                         bool mature_audience);
char *tiklite_save_preset(const char *name, const char *title, const char *category_title,
                          const char *category_id, bool mature_audience);
char *tiklite_delete_preset(const char *name);
char *tiklite_begin_browser_auth(uint64_t timeout_secs);
void tiklite_cancel_browser_auth(void);
char *tiklite_fetch_creator_status(void);
char *tiklite_get_cached_status(void);
char *tiklite_query_categories(const char *query);
char *tiklite_create_broadcast(const char *title, const char *category_title,
                               const char *category_id, bool mature_audience);
char *tiklite_close_broadcast(void);
char *tiklite_close_broadcast_fast(uint64_t timeout_secs);
bool tiklite_recover_orphaned(void);
char *tiklite_get_live_session(void);
bool tiklite_has_credential(void);
bool tiklite_has_live_session(void);
bool tiklite_is_starting(void);
bool tiklite_is_auth_active(void);
void tiklite_set_shutdown(bool shutting_down);
char *tiklite_get_version(void);
char *tiklite_check_updates(void);
char *tiklite_get_cached_update(void);
char *tiklite_skip_update_version(const char *version);
char *tiklite_chat_connect(const char *username);
void tiklite_chat_disconnect(void);
char *tiklite_chat_poll(void);
bool tiklite_chat_is_active(void);

#ifdef __cplusplus
}

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

namespace tiklite {

struct RpcResult {
    bool ok = false;
    QJsonValue data;
    QString error;
};

inline RpcResult takeRpc(char *raw)
{
    RpcResult out;
    if (!raw) {
        out.error = QStringLiteral("Empty response from TikLite engine");
        return out;
    }
    QByteArray payload(raw);
    tiklite_free_str(raw);

    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(payload, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        out.error = QStringLiteral("Malformed response from TikLite engine");
        return out;
    }
    QJsonObject obj = doc.object();
    out.ok = obj.value(QStringLiteral("ok")).toBool(false);
    out.data = obj.value(QStringLiteral("data"));
    out.error = obj.value(QStringLiteral("error")).toString();
    return out;
}

} // namespace tiklite
#endif
