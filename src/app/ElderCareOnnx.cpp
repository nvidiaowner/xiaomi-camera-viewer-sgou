#include "app/ElderCareOnnx.h"

#include <windows.h>
#include <algorithm>
#include <bit>
#include <cmath>

#if __has_include(<onnxruntime_c_api.h>)
#include <onnxruntime_c_api.h>
#endif

namespace xv {
namespace {

struct Letterbox {
    float scale, x, y;
    Letterbox(int w, int h, int nw, int nh)
        : scale(std::min(float(nw)/w, float(nh)/h)),
          x((nw - w*scale)/2), y((nh - h*scale)/2) {}
};

float iou(const CarePerson& a, const CarePerson& b) {
    const float width = std::max(0.f, std::min(a.right,b.right) - std::max(a.left,b.left));
    const float height = std::max(0.f, std::min(a.bottom,b.bottom) - std::max(a.top,b.top));
    const float area = width*height;
    return area / ((a.right-a.left)*(a.bottom-a.top) + (b.right-b.left)*(b.bottom-b.top) - area);
}

CarePose posture(const CarePerson& p, const ElderCareConfig& c, CarePoint shift) {
    auto in = [&](const CareZone& zone, float x, float y) {
        return inCareZone(zone, x-shift[0], y-shift[1]);
    };
    const float x = (p.left+p.right)/2, y = (p.top+p.bottom)/2;
    const bool bed = in(c.bedZone,x,y);
    const bool edge = in(c.sitUpZone,x,y);
    bool upright = false, dangling = false, torsoInBed = false;
    int floorPoints = 0;
    for (int side : {0, 1}) {
        const auto& shoulder = p.joints[5+side];
        const auto& hip = p.joints[11+side];
        if (shoulder.confidence >= .40f && hip.confidence >= .40f) {
            const float rise = hip.y - shoulder.y;
            upright |= rise > .075f && rise > 1.6f * std::abs(hip.x - shoulder.x);
        }
        for (int part : {5, 11, 13, 15}) {
            const auto& j = p.joints[part+side];
            if (j.confidence < .35f) continue;
            const bool leg = part >= 13;
            const bool atEdge = in(c.sitUpZone,j.x,j.y);
            if (!leg && in(c.bedZone,j.x,j.y)) torsoInBed = true;
            if (leg && atEdge && j.y-shift[1] > .66f &&
                (hip.confidence < .35f || j.y > hip.y+.06f)) dangling = true;
            if (in(c.toiletFloorZone,j.x,j.y) && (!atEdge || (!leg && !bed))) ++floorPoints;
        }
    }
    if (floorPoints >= 2 || (in(c.toiletFloorZone,x,y) && !edge && !bed) ||
        (floorPoints && !torsoInBed && !bed)) return CarePose::ToiletOrOffBed;
    if (dangling || ((bed || edge || torsoInBed) && upright)) return CarePose::SitUp;
    // Box-only models have no joints. Use the lower centre only when the torso
    // is outside the bed, so a long recumbent box is not treated as upright.
    if (!bed && !torsoInBed && in(c.toiletFloorZone,x,p.bottom-.01f) &&
        !in(c.sitUpZone,x,p.bottom-.01f)) return CarePose::ToiletOrOffBed;
    if (edge && (p.bottom-p.top) > (p.right-p.left)*1.6f) return CarePose::SitUp;
    return bed || torsoInBed ? CarePose::LyingInBed : CarePose::Unknown;
}

} // namespace

CareEvidence CareDetections::classify(const ElderCareConfig& c, CarePoint offset) {
    CareEvidence result{0};
    std::erase_if(people, [&](const auto& p) {
        const float x = (p.left+p.right)/2-offset[0], y = (p.top+p.bottom)/2-offset[1];
        return inChair(x,y) && !inCareZone(c.bedZone,x,y);
    });
    // Require a higher confidence (>= 0.38) to trigger an alert on a lone person,
    // while keeping secondary detections (>= 0.25) so closely overlapping caregivers
    // still register as 2+ people and suppress false alarms.
    const bool hasStrong = std::ranges::any_of(people, [](const auto& p) {
        return p.confidence >= .38f;
    });
    std::erase_if(people, [&](const auto& p) {
        return hasStrong ? p.confidence < .25f : p.confidence < .38f;
    });
    for (auto& p : people) {
        p.pose = posture(p, c, offset);
        if (p.confidence >= .38f) {
            result.pose = std::max(result.pose, p.pose);
        }
        ++result.personCount;
    }
    return result;
}

std::optional<CareDetections> ElderCareOnnx::decode(std::span<const float> out, int rows, int cols,
                                                   int w, int h, int nw, int nh) {
    const bool transposed = rows == 56 || rows == 84;
    const int fields = transposed ? rows : cols, n = transposed ? cols : rows;
    if ((fields != 56 && fields != 84) || n < 1 || out.size() != size_t(rows)*cols)
        return std::nullopt;
    const Letterbox box(w,h,nw,nh);
    auto unpadX = [&](float v) { return std::clamp((v-box.x)/(box.scale*w), 0.f, 1.f); };
    auto unpadY = [&](float v) { return std::clamp((v-box.y)/(box.scale*h), 0.f, 1.f); };
    std::vector<CarePerson> proposals;
    for (int i = 0; i < n; ++i) {
        auto at = [&](int field) { return out[transposed ? field*n+i : i*fields+field]; };
        if (!(at(4) >= .25f)) continue; // COCO class zero is person
        CarePerson p{unpadX(at(0)-at(2)/2), unpadY(at(1)-at(3)/2),
                     unpadX(at(0)+at(2)/2), unpadY(at(1)+at(3)/2), at(4)};
        if (!(p.left < p.right && p.top < p.bottom)) continue;
        if (fields == 56) {
            for (int j = 0; j < 17; ++j)
                p.joints[j] = {unpadX(at(5+3*j)), unpadY(at(6+3*j)), at(7+3*j)};
        }
        proposals.push_back(p);
    }
    std::ranges::sort(proposals, std::greater{}, &CarePerson::confidence);
    CareDetections result;
    for (const auto& p : proposals)
        if (std::ranges::none_of(result.people, [&](const auto& q) { return iou(p,q) > .60f; }))
            result.people.push_back(p);
    return result;
}

#ifdef ORT_API_VERSION
namespace {
struct OrtFailure {};
}

struct ElderCareOnnx::Session {
    HMODULE module = nullptr;
    const OrtApi* api = nullptr;
    OrtEnv* env = nullptr;
    OrtSession* session = nullptr;
    OrtMemoryInfo* memory = nullptr;
    std::string input, output;
    std::array<int64_t,4> shape{};
    std::vector<float> tensor;

    ~Session() {
        if (api) {
            api->ReleaseMemoryInfo(memory);
            api->ReleaseSession(session);
            api->ReleaseEnv(env);
        }
        if (module) FreeLibrary(module);
    }

    void check(OrtStatus* status) const {
        if (status) {
            api->ReleaseStatus(status);
            throw OrtFailure{};
        }
    }

    bool open() {
        std::wstring file(32768, L'\0');
        file.resize(GetModuleFileNameW(nullptr, file.data(), static_cast<DWORD>(file.size())));
        const auto dir = std::filesystem::path(file).parent_path();
        const auto model = dir / L"yolo11n-pose.onnx";
        if (GetFileAttributesW(model.c_str()) == INVALID_FILE_ATTRIBUTES ||
            GetFileAttributesW((dir / L"onnxruntime.dll").c_str()) == INVALID_FILE_ATTRIBUTES) return false;
        module = LoadLibraryW(L"onnxruntime.dll");
        if (!module) return false;
        const auto getApi = std::bit_cast<decltype(&OrtGetApiBase)>(GetProcAddress(module, "OrtGetApiBase"));
        if (!getApi || !(api = getApi()->GetApi(ORT_API_VERSION))) return false;
        check(api->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "ElderCare", &env));
        OrtSessionOptions* options = nullptr;
        check(api->CreateSessionOptions(&options));
        std::unique_ptr<OrtSessionOptions, decltype(api->ReleaseSessionOptions)> opts(options, api->ReleaseSessionOptions);
        check(api->SetIntraOpNumThreads(options, 2));
        check(api->CreateSession(env, model.c_str(), options, &session));
        check(api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &memory));

        OrtAllocator* allocator = nullptr;
        check(api->GetAllocatorWithDefaultOptions(&allocator));
        char* name = nullptr;
        check(api->SessionGetInputName(session, 0, allocator, &name));
        input = name;
        check(api->AllocatorFree(allocator, name));
        check(api->SessionGetOutputName(session, 0, allocator, &name));
        output = name;
        check(api->AllocatorFree(allocator, name));

        OrtTypeInfo* info = nullptr;
        check(api->SessionGetInputTypeInfo(session, 0, &info));
        std::unique_ptr<OrtTypeInfo, decltype(api->ReleaseTypeInfo)> type(info, api->ReleaseTypeInfo);
        const OrtTensorTypeAndShapeInfo* dims = nullptr;
        check(api->CastTypeInfoToTensorInfo(info, &dims));
        size_t rank = 0;
        check(api->GetDimensionsCount(dims, &rank));
        if (rank != 4) return false;
        check(api->GetDimensions(dims, shape.data(), rank));
        shape[0] = 1;
        for (int i : {2,3}) if (shape[i] < 0) shape[i] = 640;
        return shape[1] == 3 && shape[2] > 0 && shape[2] <= 4096 && shape[3] > 0 && shape[3] <= 4096;
    }

    std::optional<CareDetections> run(std::span<const uint8_t> pixels, int w, int h) {
        const int nw = static_cast<int>(shape[3]), nh = static_cast<int>(shape[2]);
        const Letterbox box(w,h,nw,nh);
        tensor.assign(nw*nh*3, 114.f/255);
        for (int y = 0; y < nh; ++y) {
            const int sy = static_cast<int>(std::floor((y+.5f-box.y)/box.scale));
            if (sy < 0 || sy >= h) continue;
            for (int x = 0; x < nw; ++x) {
                const int sx = static_cast<int>(std::floor((x+.5f-box.x)/box.scale));
                if (sx < 0 || sx >= w) continue;
                for (int k = 0; k < 3; ++k)
                    tensor[(k*nh+y)*nw+x] = pixels[(sy*w+sx)*4+2-k] / 255.f;
            }
        }
        OrtValue* value = nullptr;
        check(api->CreateTensorWithDataAsOrtValue(memory, tensor.data(), tensor.size()*sizeof(float),
              shape.data(), shape.size(), ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &value));
        using Value = std::unique_ptr<OrtValue, decltype(api->ReleaseValue)>;
        Value in(value, api->ReleaseValue);
        const char* inputName = input.c_str();
        const char* outputName = output.c_str();
        const OrtValue* feed = in.get();
        OrtValue* raw = nullptr;
        check(api->Run(session, nullptr, &inputName, &feed, 1, &outputName, 1, &raw));
        Value out(raw, api->ReleaseValue);
        OrtTensorTypeAndShapeInfo* info = nullptr;
        check(api->GetTensorTypeAndShape(out.get(), &info));
        std::unique_ptr<OrtTensorTypeAndShapeInfo, decltype(api->ReleaseTensorTypeAndShapeInfo)>
            dims(info, api->ReleaseTensorTypeAndShapeInfo);
        size_t rank = 0;
        check(api->GetDimensionsCount(info, &rank));
        ONNXTensorElementDataType element{};
        check(api->GetTensorElementType(info, &element));
        if (rank != 3 || element != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) return std::nullopt;
        int64_t sizes[3]{};
        check(api->GetDimensions(info, sizes, rank));
        if (sizes[0] != 1) return std::nullopt;
        void* data = nullptr;
        check(api->GetTensorMutableData(out.get(), &data));
        return decode({static_cast<float*>(data), static_cast<size_t>(sizes[1]*sizes[2])},
                      static_cast<int>(sizes[1]), static_cast<int>(sizes[2]), w,h,nw,nh);
    }
};
#else
struct ElderCareOnnx::Session {};
#endif

ElderCareOnnx::ElderCareOnnx() = default;
ElderCareOnnx::~ElderCareOnnx() = default;

std::optional<CareDetections> ElderCareOnnx::detect(std::span<const uint8_t> bgra, int w, int h) {
#ifdef ORT_API_VERSION
    if (w < 1 || h < 1 || bgra.size() != size_t(w)*h*4) return std::nullopt;
    try {
        if (!session_) {
            auto session = std::make_unique<Session>();
            if (!session->open()) return std::nullopt;
            session_ = std::move(session);
        }
        return session_->run(bgra,w,h);
    } catch (const OrtFailure&) {
        return std::nullopt;
    }
#else
    (void)bgra; (void)w; (void)h;
    return std::nullopt;
#endif
}

} // namespace xv
