## xournalpp-thumbnailer executable ##

if (WIN32)
  # Windows does not support the thumbnailer like this
  return ()
endif ()

if (DEV_ENABLE_GCOV)
  add_compile_options("--coverage")
  add_link_options("--coverage")
endif (DEV_ENABLE_GCOV)

add_executable (xournalpp-thumbnailer
  xournalpp-thumbnailer.cpp
  ThumbnailerHelpers.h
)

target_compile_features (xournalpp-thumbnailer PRIVATE cxx_std_20)
target_link_libraries (xournalpp-thumbnailer PRIVATE xoj::util_core)

## Install ##

install (TARGETS xournalpp-thumbnailer
  RUNTIME DESTINATION bin
  COMPONENT xournalpp-thumbnailer
)
