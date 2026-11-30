# Golden generator (SCRIPT for howdy_add_golden_test, SUPERSET): every CTest name with its labels.
# Inputs: CTEST, BUILD_DIR. Sets GOLDEN_OUTPUT to sorted "<name>" or "<name> labels=<a>,<b>" lines.
foreach(required IN ITEMS CTEST BUILD_DIR)
  if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
    message(FATAL_ERROR "ctest_inventory.cmake: ${required} is required")
  endif()
endforeach()

execute_process(
  COMMAND "${CTEST}" --test-dir "${BUILD_DIR}" --show-only=json-v1
  RESULT_VARIABLE ctest_result
  OUTPUT_VARIABLE inventory_json
  ERROR_VARIABLE ctest_error
)
if(NOT ctest_result EQUAL 0)
  message(FATAL_ERROR "ctest --show-only failed in ${BUILD_DIR}: ${ctest_error}")
endif()

string(JSON test_count LENGTH "${inventory_json}" tests)
set(entries)
if(test_count GREATER 0)
  math(EXPR last_test "${test_count} - 1")
  foreach(test_index RANGE ${last_test})
    string(JSON test_name GET "${inventory_json}" tests ${test_index} name)
    set(labels)
    string(JSON property_count ERROR_VARIABLE no_properties
           LENGTH "${inventory_json}" tests ${test_index} properties)
    if(NOT no_properties AND property_count GREATER 0)
      math(EXPR last_property "${property_count} - 1")
      foreach(property_index RANGE ${last_property})
        string(JSON property_name GET "${inventory_json}"
               tests ${test_index} properties ${property_index} name)
        if(property_name STREQUAL "LABELS")
          string(JSON label_count LENGTH "${inventory_json}"
                 tests ${test_index} properties ${property_index} value)
          math(EXPR last_label "${label_count} - 1")
          foreach(label_index RANGE ${last_label})
            string(JSON label GET "${inventory_json}"
                   tests ${test_index} properties ${property_index} value ${label_index})
            list(APPEND labels "${label}")
          endforeach()
        endif()
      endforeach()
    endif()
    set(entry "${test_name}")
    if(labels)
      list(SORT labels)
      string(JOIN "," label_text ${labels})
      string(APPEND entry " labels=${label_text}")
    endif()
    list(APPEND entries "${entry}")
  endforeach()
endif()
list(SORT entries)

set(GOLDEN_OUTPUT "")
foreach(entry IN LISTS entries)
  string(APPEND GOLDEN_OUTPUT "${entry}\n")
endforeach()
