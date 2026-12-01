#include "pam/entrypoint.hpp"

#include <security/pam_modules.h>

// Authentication is the only supported PAM service-module operation.
PAM_EXTERN auto pam_sm_authenticate(pam_handle_t *pamh, int flags, int argc, const char **argv)
    -> int {
	return howdy::pam::PamAuthenticate(pamh, flags, argc, argv);
}
