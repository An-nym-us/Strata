// How a company wants its documents: whose they are, how they look and the size of the paper.
#pragma once

#include "Strata/Sdk.h"
#include "documents/Document.h"

#include <utility>

namespace Strata::Documents
{

	// The company a record belongs to, or the one the work is for, read as the system.
	FRecordset CompanyOf(const FRecordset& Record);
	FSender SenderOf(const FRecordset& Company);
	FLook LookOf(const FRecordset& Company);
	// The width and height of the company's paper, in millimetres.
	std::pair<double, double> PaperOf(const FRecordset& Company);
	// The lines a text was written in.
	std::vector<std::string> LinesIn(std::string_view Text);

} // namespace Strata::Documents
