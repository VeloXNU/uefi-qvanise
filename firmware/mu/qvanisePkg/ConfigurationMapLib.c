#include <Library/ConfigurationMapLib.h>

VOID
GetConfigurationMap (
  OUT EFI_CONFIGURATION_ENTRY_DESCRIPTOR **ConfigurationDescriptor,
  OUT UINT8                              *ConfigurationDescriptorCount
  )
{
  *ConfigurationDescriptor = NULL;
  *ConfigurationDescriptorCount = 0;
}
