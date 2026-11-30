#include <sulfur/math/vector.h>
#include <sulfur/math/matrix.h>
#include <sulfur/math/quaternion.h>
#include <sulfur/math/geometry.h>
#include <sulfur/math/coordinate.h>
#include <sulfur/math.h>
#include <sulfur/status.h>

int main()
{
    const sulfur_vec3d axis = sulfur_vec3d_make(0.0, 0.0, 1.0);
    sulfur_quatd rotation{};
    return sulfur_quatd_from_axis_angle(axis, SULFUR_MATH_PI_F64, &rotation) == SULFUR_STATUS_SUCCESS ? 0 : 1;
}
