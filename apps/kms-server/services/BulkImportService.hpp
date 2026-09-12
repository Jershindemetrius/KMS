#pragma once

#include "core/common/Result.hpp"
#include "AuthService.hpp"
#include "SessionCoordinatorService.hpp"
#include <string>
#include <vector>

namespace kms::server::services {

struct ImportSummary {
    size_t totalRows{0};
    size_t importedCount{0};
    size_t failedCount{0};
    std::vector<std::string> errorMessages;
};

class BulkImportService {
public:
    static BulkImportService& instance();

    // Specific Spec Importers:
    // Faculty CSV format: Karunya Mail, Password(DOB), Course Coordinator
    [[nodiscard]] core::Result<ImportSummary> importFacultyCsv(const std::string& csvContent);
    [[nodiscard]] core::Result<ImportSummary> importFacultyCsvFile(const std::string& filePath);

    // Student CSV format: Karunya Mail, Register No, Password(DOB), Mac Address, IP Address / Host Name
    [[nodiscard]] core::Result<ImportSummary> importStudentCsv(const std::string& csvContent);
    [[nodiscard]] core::Result<ImportSummary> importStudentCsvFile(const std::string& filePath);

    // General user / roster importers
    [[nodiscard]] core::Result<ImportSummary> importUsersFromCsv(const std::string& csvContent);
    [[nodiscard]] core::Result<ImportSummary> importClassRosterCsv(const core::ClassId& classId, const std::string& csvContent);

private:
    BulkImportService() = default;
};

} // namespace kms::server::services
