#pragma once
// TfLiteModel.h — TensorFlow Lite FlatBuffer Model (.tflite) Reader

namespace Formats {
namespace AiDataDetail {

// ============================================================================
// 6. TensorFlow Lite FlatBuffer Model (.tflite)
// ============================================================================
// TensorType of schema.fbs (0..22)
inline const wchar_t* TfLiteTypeName(uint8_t t) {
    static const wchar_t* const kTypes[] = {
        L"FLOAT32", L"FLOAT16", L"INT32", L"UINT8", L"INT64", L"STRING", L"BOOL", L"INT16", L"COMPLEX64", L"INT8", L"FLOAT64", L"COMPLEX128",
        L"UINT64", L"RESOURCE", L"VARIANT", L"UINT32", L"UINT16", L"INT4", L"BFLOAT16", L"INT2", L"UINT4", L"FLOAT8_E4M3FN", L"FLOAT8_E5M2"
    };
    return (t < sizeof(kTypes) / sizeof(kTypes[0])) ? kTypes[t] : L"TENSOR";
}

// BuiltinOperator of schema.fbs (0..209)
inline std::wstring TfLiteBuiltinOpName(int32_t code) {
    static const wchar_t* const kOps[] = {
        L"ADD", L"AVERAGE_POOL_2D", L"CONCATENATION", L"CONV_2D", L"DEPTHWISE_CONV_2D", L"DEPTH_TO_SPACE",
        L"DEQUANTIZE", L"EMBEDDING_LOOKUP", L"FLOOR", L"FULLY_CONNECTED", L"HASHTABLE_LOOKUP", L"L2_NORMALIZATION",
        L"L2_POOL_2D", L"LOCAL_RESPONSE_NORMALIZATION", L"LOGISTIC", L"LSH_PROJECTION", L"LSTM", L"MAX_POOL_2D",
        L"MUL", L"RELU", L"RELU_N1_TO_1", L"RELU6", L"RESHAPE", L"RESIZE_BILINEAR", L"RNN", L"SOFTMAX",
        L"SPACE_TO_DEPTH", L"SVDF", L"TANH", L"CONCAT_EMBEDDINGS", L"SKIP_GRAM", L"CALL", L"CUSTOM",
        L"EMBEDDING_LOOKUP_SPARSE", L"PAD", L"UNIDIRECTIONAL_SEQUENCE_RNN", L"GATHER", L"BATCH_TO_SPACE_ND",
        L"SPACE_TO_BATCH_ND", L"TRANSPOSE", L"MEAN", L"SUB", L"DIV", L"SQUEEZE", L"UNIDIRECTIONAL_SEQUENCE_LSTM",
        L"STRIDED_SLICE", L"BIDIRECTIONAL_SEQUENCE_RNN", L"EXP", L"TOPK_V2", L"SPLIT", L"LOG_SOFTMAX", L"DELEGATE",
        L"BIDIRECTIONAL_SEQUENCE_LSTM", L"CAST", L"PRELU", L"MAXIMUM", L"ARG_MAX", L"MINIMUM", L"LESS", L"NEG",
        L"PADV2", L"GREATER", L"GREATER_EQUAL", L"LESS_EQUAL", L"SELECT", L"SLICE", L"SIN", L"TRANSPOSE_CONV",
        L"SPARSE_TO_DENSE", L"TILE", L"EXPAND_DIMS", L"EQUAL", L"NOT_EQUAL", L"LOG", L"SUM", L"SQRT", L"RSQRT",
        L"SHAPE", L"POW", L"ARG_MIN", L"FAKE_QUANT", L"REDUCE_PROD", L"REDUCE_MAX", L"PACK", L"LOGICAL_OR",
        L"ONE_HOT", L"LOGICAL_AND", L"LOGICAL_NOT", L"UNPACK", L"REDUCE_MIN", L"FLOOR_DIV", L"REDUCE_ANY", L"SQUARE",
        L"ZEROS_LIKE", L"FILL", L"FLOOR_MOD", L"RANGE", L"RESIZE_NEAREST_NEIGHBOR", L"LEAKY_RELU",
        L"SQUARED_DIFFERENCE", L"MIRROR_PAD", L"ABS", L"SPLIT_V", L"UNIQUE", L"CEIL", L"REVERSE_V2", L"ADD_N",
        L"GATHER_ND", L"COS", L"WHERE", L"RANK", L"ELU", L"REVERSE_SEQUENCE", L"MATRIX_DIAG", L"QUANTIZE",
        L"MATRIX_SET_DIAG", L"ROUND", L"HARD_SWISH", L"IF", L"WHILE", L"NON_MAX_SUPPRESSION_V4",
        L"NON_MAX_SUPPRESSION_V5", L"SCATTER_ND", L"SELECT_V2", L"DENSIFY", L"SEGMENT_SUM", L"BATCH_MATMUL",
        L"PLACEHOLDER_FOR_GREATER_OP_CODES", L"CUMSUM", L"CALL_ONCE", L"BROADCAST_TO", L"RFFT2D", L"CONV_3D",
        L"IMAG", L"REAL", L"COMPLEX_ABS", L"HASHTABLE", L"HASHTABLE_FIND", L"HASHTABLE_IMPORT", L"HASHTABLE_SIZE",
        L"REDUCE_ALL", L"CONV_3D_TRANSPOSE", L"VAR_HANDLE", L"READ_VARIABLE", L"ASSIGN_VARIABLE", L"BROADCAST_ARGS",
        L"RANDOM_STANDARD_NORMAL", L"BUCKETIZE", L"RANDOM_UNIFORM", L"MULTINOMIAL", L"GELU", L"DYNAMIC_UPDATE_SLICE",
        L"RELU_0_TO_1", L"UNSORTED_SEGMENT_PROD", L"UNSORTED_SEGMENT_MAX", L"UNSORTED_SEGMENT_SUM", L"ATAN2",
        L"UNSORTED_SEGMENT_MIN", L"SIGN", L"BITCAST", L"BITWISE_XOR", L"RIGHT_SHIFT", L"STABLEHLO_LOGISTIC",
        L"STABLEHLO_ADD", L"STABLEHLO_DIVIDE", L"STABLEHLO_MULTIPLY", L"STABLEHLO_MAXIMUM", L"STABLEHLO_RESHAPE",
        L"STABLEHLO_CLAMP", L"STABLEHLO_CONCATENATE", L"STABLEHLO_BROADCAST_IN_DIM", L"STABLEHLO_CONVOLUTION",
        L"STABLEHLO_SLICE", L"STABLEHLO_CUSTOM_CALL", L"STABLEHLO_REDUCE", L"STABLEHLO_ABS", L"STABLEHLO_AND",
        L"STABLEHLO_COSINE", L"STABLEHLO_EXPONENTIAL", L"STABLEHLO_FLOOR", L"STABLEHLO_LOG", L"STABLEHLO_MINIMUM",
        L"STABLEHLO_NEGATE", L"STABLEHLO_OR", L"STABLEHLO_POWER", L"STABLEHLO_REMAINDER", L"STABLEHLO_RSQRT",
        L"STABLEHLO_SELECT", L"STABLEHLO_SUBTRACT", L"STABLEHLO_TANH", L"STABLEHLO_SCATTER", L"STABLEHLO_COMPARE",
        L"STABLEHLO_CONVERT", L"STABLEHLO_DYNAMIC_SLICE", L"STABLEHLO_DYNAMIC_UPDATE_SLICE", L"STABLEHLO_PAD",
        L"STABLEHLO_IOTA", L"STABLEHLO_DOT_GENERAL", L"STABLEHLO_REDUCE_WINDOW", L"STABLEHLO_SORT",
        L"STABLEHLO_WHILE", L"STABLEHLO_GATHER", L"STABLEHLO_TRANSPOSE", L"DILATE", L"STABLEHLO_RNG_BIT_GENERATOR",
        L"REDUCE_WINDOW", L"STABLEHLO_COMPOSITE", L"STABLEHLO_SHIFT_LEFT", L"STABLEHLO_CBRT", L"STABLEHLO_CASE"
    };
    if (code >= 0 && static_cast<size_t>(code) < sizeof(kOps) / sizeof(kOps[0])) return kOps[code];
    return L"OP_" + std::to_wstring(code);
}

inline bool ParseTfLiteModel(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    if (raw.size() < 16) return false;
    const uint8_t* buf = raw.data();
    size_t len = raw.size();
    // Support standard ("TFL3" at +4) and size-prefixed ("TFL3" at +8) FlatBuffers
    if (std::memcmp(buf + 4, "TFL3", 4) != 0 && std::memcmp(buf + 4, "TFL2", 4) != 0 && std::memcmp(buf + 4, "TFLI", 4) != 0) {
        if (len >= 20 && (std::memcmp(buf + 8, "TFL3", 4) == 0 || std::memcmp(buf + 8, "TFL2", 4) == 0 || std::memcmp(buf + 8, "TFLI", 4) == 0)) {
            buf += 4;
            len -= 4;
        } else {
            return false;
        }
    }

    FbTable model;
    if (!GetFbRootTable(buf, len, model)) return false;

    uint32_t version = model.GetU32(0, 3);
    std::string desc = model.GetString(3);

    // Operator codes (slot 1)
    std::vector<std::wstring> opCodes;
    uint32_t opCodeCnt = 0;
    size_t opCodeVec = model.GetVector(1, opCodeCnt);
    if (opCodeVec && opCodeCnt <= 4096) {
        for (uint32_t i = 0; i < opCodeCnt && opCodeVec + (i + 1) * 4 <= len; ++i) {
            size_t elemOff = opCodeVec + i * 4;
            uint32_t uoff = RdU32LE(buf + elemOff);
            FbTable oc;
            if (uoff && elemOff + uoff <= len && oc.Init(buf, len, elemOff + uoff)) {
                int8_t depCode = oc.GetI8(0, 0);
                std::string custom = oc.GetString(1);
                int32_t builtinCode = oc.GetI32(3, static_cast<int32_t>(static_cast<uint8_t>(depCode)));
                if (builtinCode == 0 && depCode != 0) builtinCode = static_cast<uint8_t>(depCode);
                std::wstring nm = TfLiteBuiltinOpName(builtinCode);
                if (!custom.empty()) nm += L" (" + PathUtils::Utf8ToWide(custom) + L")";
                opCodes.push_back(nm);
            }
        }
    }

    // Buffers (slot 4) for weight previews
    uint32_t bufCnt = 0;
    size_t bufVec = model.GetVector(4, bufCnt);
    auto getBufferBytes = [&](uint32_t bIdx, const uint8_t*& outPtr, uint32_t& outLen) -> bool {
        outPtr = nullptr; outLen = 0;
        if (!bufVec || bIdx >= bufCnt || bufVec + (bIdx + 1) * 4 > len) return false;
        size_t elemOff = bufVec + bIdx * 4;
        uint32_t uoff = RdU32LE(buf + elemOff);
        FbTable bt;
        if (!uoff || elemOff + uoff > len || !bt.Init(buf, len, elemOff + uoff)) return false;
        size_t dp = bt.GetVector(0, outLen);
        if (!dp || outLen > len - dp) return false;
        outPtr = buf + dp;
        return outLen > 0;
    };

    SpreadsheetSheet tensorSheet;
    tensorSheet.name = L"TFLite_Tensors";
    tensorSheet.rows.push_back({ L"Subgraph", L"Tensor #", L"Name", L"Type", L"Shape", L"Buffer Preview", L"Quantization", L"Role" });
    tensorSheet.rows.push_back({ L"(model)", L"v" + std::to_wstring(version), PathUtils::Utf8ToWide(desc), L"FlatBuffer", std::to_wstring(bufCnt) + L" buffers", L"", L"", L"" });

    // Model metadata (slot 6): a name and a buffer, e.g. "min_runtime_version" = "1.5.0"
    uint32_t mdCnt = 0;
    size_t mdVec = model.GetVector(6, mdCnt);
    for (uint32_t i = 0; mdVec && i < std::min<uint32_t>(mdCnt, 64) && mdVec + (i + 1) * 4 <= len; ++i) {
        size_t elemOff = mdVec + i * 4;
        uint32_t uoff = RdU32LE(buf + elemOff);
        FbTable md;
        if (!uoff || elemOff + uoff > len || !md.Init(buf, len, elemOff + uoff)) continue;
        std::wstring value;
        const uint8_t* bp = nullptr; uint32_t bl = 0;
        if (getBufferBytes(md.GetU32(1, 0), bp, bl)) {
            size_t n = bl;
            while (n > 0 && bp[n - 1] == 0) --n;
            bool printable = n > 0 && n <= 96;
            for (size_t k = 0; printable && k < n; ++k) if (bp[k] < 0x20 || bp[k] > 0x7E) printable = false;
            value = printable ? PathUtils::Utf8ToWide(std::string_view(reinterpret_cast<const char*>(bp), n)) : (std::to_wstring(bl) + L" B");
        }
        tensorSheet.rows.push_back({ L"(metadata)", std::to_wstring(i), PathUtils::Utf8ToWide(md.GetString(0)), L"", L"", value, L"", L"" });
    }

    // Signature defs (slot 7): the names a tensor is fed or read by, per subgraph
    std::map<std::pair<uint32_t, uint32_t>, std::wstring> sigNames;
    uint32_t sigCnt = 0;
    size_t sigVec = model.GetVector(7, sigCnt);
    for (uint32_t i = 0; sigVec && i < std::min<uint32_t>(sigCnt, 64) && sigVec + (i + 1) * 4 <= len; ++i) {
        size_t elemOff = sigVec + i * 4;
        uint32_t uoff = RdU32LE(buf + elemOff);
        FbTable sd;
        if (!uoff || elemOff + uoff > len || !sd.Init(buf, len, elemOff + uoff)) continue;
        const std::wstring key = PathUtils::Utf8ToWide(sd.GetString(2));
        const uint32_t sgIndex = sd.GetU32(4, 0);
        for (uint16_t slot = 0; slot < 2; ++slot) {
            uint32_t mCnt = 0;
            size_t mVec = sd.GetVector(slot, mCnt);
            for (uint32_t m = 0; mVec && m < std::min<uint32_t>(mCnt, 512) && mVec + (m + 1) * 4 <= len; ++m) {
                size_t mOff = mVec + m * 4;
                uint32_t mu = RdU32LE(buf + mOff);
                FbTable tm;
                if (!mu || mOff + mu > len || !tm.Init(buf, len, mOff + mu)) continue;
                std::wstring& dst = sigNames[{ sgIndex, tm.GetU32(1, 0) }];
                if (!dst.empty()) dst += L", ";
                dst += key + L":" + PathUtils::Utf8ToWide(tm.GetString(0));
            }
        }
    }

    SpreadsheetSheet opSheet;
    opSheet.name = L"TFLite_Operators";
    opSheet.rows.push_back({ L"Subgraph", L"Op #", L"Operator", L"Input Tensors", L"Output Tensors" });

    uint32_t sgCnt = 0;
    size_t sgVec = model.GetVector(2, sgCnt);
    if (sgVec && sgCnt <= 256) {
        for (uint32_t s = 0; s < sgCnt && sgVec + (s + 1) * 4 <= len; ++s) {
            size_t sgElem = sgVec + s * 4;
            uint32_t sgOff = RdU32LE(buf + sgElem);
            FbTable sg;
            if (!sgOff || sgElem + sgOff > len || !sg.Init(buf, len, sgElem + sgOff)) continue;
            std::string sgName = sg.GetString(4);
            std::wstring sgLbl = sgName.empty() ? (L"sg_" + std::to_wstring(s)) : PathUtils::Utf8ToWide(sgName);

            // the subgraph's own inputs (slot 1) and outputs (slot 2)
            std::set<int32_t> sgInputs, sgOutputs;
            for (uint16_t slot = 1; slot <= 2; ++slot) {
                uint32_t n = 0;
                size_t vp = sg.GetVector(slot, n);
                for (uint32_t k = 0; vp && k < std::min<uint32_t>(n, 4096) && vp + (k + 1) * 4 <= len; ++k)
                    (slot == 1 ? sgInputs : sgOutputs).insert(RdI32LE(buf + vp + k * 4));
            }

            uint32_t tCnt = 0;
            size_t tVec = sg.GetVector(0, tCnt);
            for (uint32_t t = 0; t < std::min<uint32_t>(tCnt, 500) && tVec && tVec + (t + 1) * 4 <= len; ++t) {
                size_t tElem = tVec + t * 4;
                uint32_t tOff = RdU32LE(buf + tElem);
                FbTable tt;
                if (!tOff || tElem + tOff > len || !tt.Init(buf, len, tElem + tOff)) continue;

                uint32_t dimCnt = 0;
                size_t dimVec = tt.GetVector(0, dimCnt);
                std::wstring shStr = L"[";
                for (uint32_t d = 0; d < std::min<uint32_t>(dimCnt, 16) && dimVec && dimVec + (d + 1) * 4 <= len; ++d) {
                    if (d > 0) shStr += L", ";
                    shStr += std::to_wstring(RdI32LE(buf + dimVec + d * 4));
                }
                shStr += L"]";

                uint8_t dt = tt.GetU8(1, 0);
                uint32_t bIdx = tt.GetU32(2, 0);
                std::string tName = tt.GetString(3);

                std::wstring preview;
                const uint8_t* bp = nullptr; uint32_t bl = 0;
                if (getBufferBytes(bIdx, bp, bl)) {
                    preview = std::to_wstring(bl) + L" B";
                    if (dt == 0 && bl >= 4) preview += L" (" + FmtDouble(RdF32LE(bp)) + L"...)";
                }

                // QuantizationParameters (slot 4): scale [float] (slot 2), zero_point [long] (slot 3), per tensor or per channel
                std::wstring quant;
                FbTable qp;
                if (tt.GetTable(4, qp)) {
                    uint32_t sc = 0, zc = 0;
                    const size_t sv = qp.GetVector(2, sc);
                    const size_t zv = qp.GetVector(3, zc);
                    if (sv && sc > 0 && sv + 4 <= len) {
                        quant = L"scale=" + FmtDouble(RdF32LE(buf + sv));
                        if (zv && zc > 0 && zv + 8 <= len) {
                            int64_t zp = 0;
                            std::memcpy(&zp, buf + zv, 8);
                            quant += L" zero=" + std::to_wstring(zp);
                        }
                        if (sc > 1) quant += L" (" + std::to_wstring(sc) + L" channels, axis " + std::to_wstring(qp.GetI32(5, 0)) + L")";
                    }
                }

                std::wstring role;
                if (sgInputs.count(static_cast<int32_t>(t))) role = L"input";
                if (sgOutputs.count(static_cast<int32_t>(t))) role += role.empty() ? L"output" : L", output";
                auto sn = sigNames.find({ s, t });
                if (sn != sigNames.end()) role += (role.empty() ? L"" : L" ") + (L"[" + sn->second + L"]");
                tensorSheet.rows.push_back({ sgLbl, std::to_wstring(t), PathUtils::Utf8ToWide(tName), TfLiteTypeName(dt), shStr, preview, quant, role });
            }

            uint32_t oCnt = 0;
            size_t oVec = sg.GetVector(3, oCnt);
            for (uint32_t o = 0; o < std::min<uint32_t>(oCnt, 500) && oVec && oVec + (o + 1) * 4 <= len; ++o) {
                size_t oElem = oVec + o * 4;
                uint32_t oOff = RdU32LE(buf + oElem);
                FbTable ot;
                if (!oOff || oElem + oOff > len || !ot.Init(buf, len, oElem + oOff)) continue;
                uint32_t ocIdx = ot.GetU32(0, 0);
                std::wstring opName = (ocIdx < opCodes.size()) ? opCodes[ocIdx] : (L"OP_" + std::to_wstring(ocIdx));

                auto fmtIdxVec = [&](uint16_t slot) {
                    uint32_t n = 0; size_t vp = ot.GetVector(slot, n);
                    std::wstring w;
                    for (uint32_t k = 0; k < std::min<uint32_t>(n, 16) && vp && vp + (k + 1) * 4 <= len; ++k) {
                        if (k > 0) w += L", ";
                        w += std::to_wstring(RdI32LE(buf + vp + k * 4));
                    }
                    return w;
                };
                opSheet.rows.push_back({ sgLbl, std::to_wstring(o), opName, fmtIdxVec(1), fmtIdxVec(2) });
            }
        }
    }

    FinalizeSheetCols(tensorSheet);
    FinalizeSheetCols(opSheet);
    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = L"TensorFlow Lite FlatBuffer Model (.tflite)";
    out.sheets.push_back(std::move(tensorSheet));
    if (opSheet.rows.size() > 1) out.sheets.push_back(std::move(opSheet));
    out.valid = true;
    return true;
}

} // namespace AiDataDetail

inline bool ParseTfLiteModel(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) { return AiDataDetail::ParseTfLiteModel(raw, out); }

} // namespace Formats
