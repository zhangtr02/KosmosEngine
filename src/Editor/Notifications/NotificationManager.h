#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

using NotificationId = uint64_t;

enum class NotificationType
{
    Info,
    Success,
    Warning,
    Error,
    Progress
};

struct Notification
{
    NotificationId id;
    NotificationType type;
    std::string title;
    std::string detail;
    std::string stage;
    std::function<void()> cancel;
    float remaining = 0;
};

// Owned and updated by the editor thread. Background jobs publish their state through polling.
class NotificationManager
{
  public:
    NotificationId show(NotificationType type, std::string title, std::string detail = {});
    NotificationId progress(std::string title, std::string detail = {},
                            std::function<void()> cancel = {});
    void update(NotificationId id, std::string_view stage);
    void finish(NotificationId id, NotificationType type, std::string title,
                std::string error = {});
    void requestCancel(NotificationId id);
    void dismiss(NotificationId id);
    void tick(float deltaTime);
    const std::vector<Notification>& items() const { return items_; }

  private:
    Notification* find(NotificationId id);
    std::vector<Notification> items_;
    NotificationId nextId_ = 1;
};
