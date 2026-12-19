#pragma once
struct firmware { size_t size; const u8 *data; };
int kshim_request_firmware(const struct firmware **fw, const char *name);
void kshim_release_firmware(const struct firmware *fw);
#define request_firmware(fw, name, dev) kshim_request_firmware(fw, name)
#define release_firmware(fw) kshim_release_firmware(fw)
