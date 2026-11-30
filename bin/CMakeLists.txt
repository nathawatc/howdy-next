add_subdirectory(howdy)
add_subdirectory(howdy_compare)
add_subdirectory(howdy_auth_helper)
add_subdirectory(pam_howdy)

# Test seams (*_testing: config open hooks, model store faults) never reach an installed binary.
foreach(installed IN ITEMS howdy howdy_compare howdy_auth_helper pam_howdy)
  howdy_check_forbidden_closure(
    ${installed} RULE TESTING-LINK
    INVARIANT "INV-TEST-001: installed binaries never link a *_testing seam"
    FIX "link the *_testing target only from tests" DOCS "docs/INVARIANTS.md (INV-TEST-001)"
    FORBIDDEN_REGEX "_testing$"
  )
endforeach()
