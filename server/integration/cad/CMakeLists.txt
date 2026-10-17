add_library(powercommscada_integration_cad STATIC OdaDwgConverter.cpp PdfReader.cpp PdfUploadStore.cpp)
target_include_directories(powercommscada_integration_cad PUBLIC include)
target_link_libraries(powercommscada_integration_cad PUBLIC Qt6::Core)
install(FILES pdf_structure_worker.py
    DESTINATION share/powercommscada/import COMPONENT Scada)
