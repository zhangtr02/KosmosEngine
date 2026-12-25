#pragma once

#include "Editor/Selection.h"

class SceneEditing;
class NotificationManager;
class AssetManager;
class Workspace;

class AssetsPanel
{
  public:
    AssetsPanel(AssetManager& assets, Selection& selection, NotificationManager& notifications)
        : assets_(assets), selection_(selection), notifications_(notifications)
    {
    }
    void clearFilter() { filter_[0] = 0; }
    void reset()
    {
        clearFilter();
        metadataAsset_ = {};
    }
    Entity draw(Workspace& workspace, SceneEditing& editing);

  private:
    AssetManager& assets_;
    Selection& selection_;
    NotificationManager& notifications_;
    ModelId metadataAsset_;
    char filter_[64]{};
};
