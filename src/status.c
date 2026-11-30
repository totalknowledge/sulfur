#include <sulfur/status.h>

const char *sulfur_status_string(sulfur_status status)
{
    switch (status) {
    case SULFUR_STATUS_SUCCESS:
        return "Success";
    case SULFUR_STATUS_INVALID_ARGUMENT:
        return "Invalid argument";
    case SULFUR_STATUS_INVALID_DEVICE_INDEX:
        return "Invalid device index";
    case SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION:
        return "No Vulkan implementation";
    case SULFUR_STATUS_UNSUPPORTED_VULKAN_VERSION:
        return "Unsupported Vulkan API version";
    case SULFUR_STATUS_NO_PHYSICAL_DEVICES:
        return "No physical Vulkan devices";
    case SULFUR_STATUS_ENUMERATION_FAILED:
        return "Vulkan device enumeration failed";
    case SULFUR_STATUS_INITIALIZATION_FAILED:
        return "Vulkan initialization failed";
    case SULFUR_STATUS_ALLOCATION_FAILED:
        return "Memory allocation failed";
    case SULFUR_STATUS_UNSUPPORTED:
        return "Unsupported capability or memory property";
    case SULFUR_STATUS_RESOURCE_BUSY:
        return "Resource is in use";
    case SULFUR_STATUS_INVALID_RANGE:
        return "Invalid buffer range";
    case SULFUR_STATUS_DEVICE_LOST:
        return "Vulkan device lost";
    case SULFUR_STATUS_TRANSFER_FAILED:
        return "Transfer failed";
    case SULFUR_STATUS_INVALID_PROGRAM:
        return "Invalid computational program";
    case SULFUR_STATUS_COMPUTE_FAILED:
        return "Compute execution failed";
    default:
        return "Unknown status";
    }
}
