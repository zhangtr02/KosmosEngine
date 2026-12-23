#include "NotificationManager.h"

#include <algorithm>
#include <utility>

namespace
{
float duration(NotificationType type)
{
    switch (type)
    {
    case NotificationType::Info:
        return 3.0f;
    case NotificationType::Success:
        return 2.5f;
    case NotificationType::Warning:
        return 5.0f;
    case NotificationType::Error:
    case NotificationType::Progress:
        return 0.0f;
    }
    return 0.0f;
}
} // namespace

Notification* NotificationManager::find(NotificationId id)
{
    const auto it = std::ranges::find(items_, id, &Notification::id);
    return it == items_.end() ? nullptr : &*it;
}

NotificationId NotificationManager::show(NotificationType type, std::string title,
                                         std::string detail)
{
    items_.push_back(
        {nextId_++, type, std::move(title), std::move(detail), {}, {}, duration(type)});
    return items_.back().id;
}

NotificationId NotificationManager::progress(std::string title, std::string detail,
                                             std::function<void()> cancel)
{
    const auto id = show(NotificationType::Progress, std::move(title), std::move(detail));
    items_.back().cancel = std::move(cancel);
    return id;
}

void NotificationManager::update(NotificationId id, std::string_view stage)
{
    if (auto* item = find(id); item && item->type == NotificationType::Progress)
        item->stage = stage;
}

void NotificationManager::finish(NotificationId id, NotificationType type, std::string title,
                                 std::string error)
{
    auto* item = find(id);
    if (!item || item->type != NotificationType::Progress)
        return;
    item->type = type;
    item->title = std::move(title);
    if (!error.empty())
    {
        if (!item->detail.empty())
            item->detail += '\n';
        item->detail += error;
    }
    item->stage.clear();
    item->cancel = {};
    item->remaining = duration(type);
}

void NotificationManager::requestCancel(NotificationId id)
{
    if (auto* item = find(id); item && item->cancel)
    {
        item->title = "Canceling...";
        item->stage.clear();
        auto cancel = std::exchange(item->cancel, {});
        cancel();
    }
}

void NotificationManager::dismiss(NotificationId id)
{
    std::erase_if(items_,
                  [id](const Notification& item)
                  {
                      return item.id == id;
                  });
}

void NotificationManager::tick(float deltaTime)
{
    for (auto& item : items_)
        if (item.remaining > 0)
            item.remaining -= deltaTime;

    std::erase_if(items_,
                  [](const Notification& item)
                  {
                      return item.remaining <= 0 && duration(item.type) > 0;
                  });
}
