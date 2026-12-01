howdy_add_module(
  storage
  KIND domain
  TIER 1
  TIER2_PATHS src/user_model_store/transaction.cpp src/user_model_store/mutations.cpp
  SOURCES src/user_model_codec.cpp src/user_model_codec/parsing.cpp src/user_model_store.cpp
          src/user_model_store/mutations.cpp src/user_model_store/transaction.cpp
          src/user_models.cpp
  PUBLIC_DEPS howdy_base howdy_storage_readiness
  PRIVATE_DEPS howdy_runtime_paths howdy_support PkgConfig::YYJSON
)
if(BUILD_TESTING)
  howdy_add_module_testing(
    storage SOURCES testing/src/user_model_store_faults.cpp testing/src/transaction_trace.cpp
  )
endif()
