# SPDX-License-Identifier: GPL-3.0-or-later
add_library(b3ed_workspace STATIC directory_listing.cpp auto_save.cpp buffer.cpp document_file.cpp document_search.cpp edit_batch.cpp file_loader.cpp file_reader.cpp file_verifier.cpp file_saver.cpp file_filter.cpp file_ops.cpp navigation_history.cpp session.cpp session_restorer.cpp workspace.cpp)
target_link_libraries(b3ed_workspace PUBLIC b3ed_core b3ed_platform)
b3ed_set_warnings(b3ed_workspace)

if(B3ED_WITH_TOOLS)
  target_sources(b3ed_workspace PRIVATE ignore_files.cpp file_index.cpp git.cpp project_search.cpp project_tree.cpp)
endif()
