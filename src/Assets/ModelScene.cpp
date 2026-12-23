#include "ModelScene.h"
#include <glm/gtc/matrix_transform.hpp>

glm::mat4 NodeTransform::matrix() const
{
    return glm::scale(glm::translate(glm::mat4(1.0f), translation) * glm::mat4_cast(rotation),
                      scale);
}
