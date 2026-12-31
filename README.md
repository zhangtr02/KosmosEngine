# KosmosEngine

KosmosEngine 是我基于 **C++20、Vulkan 1.3 和 Slang** 独立开发的 3D 游戏引擎，面向 Windows x64。编辑器与独立运行程序共享 Runtime，离线 Cooker 负责资产预处理。渲染器采用 Clustered Forward，通过 Frame Graph 管理渲染资源和同步，支持 CPU 直接绘制与 GPU 间接绘制。

[引擎架构](#引擎架构) · [任务调度](#多线程任务系统) · [资产管线](#资产管线) · [GPU 资源管理](#gpu-资源管理) · [Frame Graph](#frame-graph) · [渲染架构](#渲染架构) · [性能评测](#性能分析与评测) · [构建与运行](#构建与运行) · [示例工程](#示例工程)

![KosmosPlayer 实机渲染的 Bistro 傍晚街景](docs/images/bistro-evening.png)

*KosmosPlayer · Amazon Lumberyard Bistro · Evening。Bistro 是单独导入的外部场景，仓库内的 [3 个示例工程](samples) 均可直接使用。*

## 引擎架构

[Runtime](src/Runtime/Engine.cpp) 连接场景、物理和渲染系统。编辑器内的 Play 与独立 Player 共用模拟和渲染逻辑。资产构建模块独立于图形设备，编辑器可在后台调用它，命令行 Cooker 也能离线完成同一任务。

```mermaid
flowchart TB
    Editor[KosmosEditor] --> Runtime
    Player[KosmosPlayer] --> Runtime
    Editor --> Cooking
    Cooker[KosmosCooker] --> Cooking
    Runtime --> Renderer
    Runtime --> Scene
    Runtime --> Physics
    Cooking --> Scene
    Cooking --> Physics
    Cooking --> Assets
    Renderer --> Animation
    Scene --> Animation
    Animation --> Assets
    Physics --> Assets
    Renderer --> Vulkan
```

*箭头从调用方指向依赖模块。图中选取了主要的 [CMake 目标](CMakeLists.txt)，省略 Core、Math、Input 等基础依赖。*

| 入口 | 职责 | 关键代码 |
| --- | --- | --- |
| [KosmosEditor](src/Editor/Editor.cpp) | 工程与场景管理、相机预览、GPU Picking、变换工具和运行时调试 | [工作区](src/Editor/Workspace.cpp) · [视口](src/Editor/Viewport/EditorViewport.cpp) |
| [KosmosPlayer](src/Player/Player.cpp) | 加载源工程、场景或已构建的内容包，独立运行或执行性能测试 | [运行时主循环](src/Runtime/Application.h) · [Benchmark](src/Player/Benchmark.cpp) |
| [KosmosCooker](src/Cooker/main.cpp) | 收集场景依赖，构建模型、纹理和物理碰撞数据，输出内容包和清单 | [AssetCooker](src/Cooking/AssetCooker.cpp) |

![KosmosEditor 中的 Materials 场景，左侧展示场景层级和各渲染 Pass 的 GPU 耗时，底部为资产面板](docs/images/editor.png)

*KosmosEditor · [Materials](samples/Rendering/Assets/Scenes/Materials.kosmos)。在同一光照下对比金属度、粗糙度和扩展材质。截图来自示例工程开发阶段，左下角的性能面板现名为 Stats。*

### 从编辑到运行

[Scene](src/Scene/Scene.cpp) 使用实体 ID 关联组件，通过[场景序列化](src/Scene/SceneSerializer.cpp)保存层级、组件、资产引用和渲染设置。[Transform System](src/Scene/Systems/TransformSystem.cpp) 缓存世界矩阵，利用脏标记更新受影响的层级。

点击 Play 后，[PlaySession](src/Runtime/PlaySession.cpp) 复制场景状态并共享模型资源。模拟以 60 Hz 固定步长推进，渲染时对物体和相机变换插值。暂停时可以单步调试，停止后丢弃运行时副本，编辑场景保留原状。

- [动画系统](src/Animation) 支持骨骼动画和 Morph Target，每个实例独立维护动画状态。
- [物理系统](src/Physics) 集成 Jolt Physics，支持刚体、网格碰撞、CCD、碰撞过滤和 Trigger。[角色控制器](src/Runtime/Simulation/CharacterController.cpp) 基于 Shape Cast 实现移动与滑动，处理斜坡、跳跃、移动平台和推箱子。

## 多线程任务系统

[Job System](src/Core/JobSystem.cpp) 通过两个优先级队列调度同一线程池，优先执行帧内任务。[Player](src/Player/Player.cpp) 在场景加载完成后切换调度模式。

- **加载阶段**　吞吐模式允许任一队列使用全部工作线程，供资产导入、纹理处理和物理碰撞数据构建使用。
- **交互阶段**　分别限制帧内和后台任务的并发度，避免后台加载占满线程池。

| 工作负载 | 如何拆分 |
| --- | --- |
| [动画更新](src/Scene/Systems/AnimationSystem.cpp) | 按正在播放的实例分块，用 `parallelFor` 独立计算姿态。 |
| [可见性与渲染准备](src/Renderer/Scene/Visibility.cpp) | 将各模型的图元展平后分块，即使场景只有一个大型模型，也能并行准备绘制数据。 |
| [纹理加载](src/Assets/Textures/TextureLoader.cpp)与[压缩](src/Assets/Textures/TextureCompressor.cpp) | 在空闲线程上并行处理多张纹理，单张纹理的编码工作可按块行拆分。 |

## 资产管线

[模型导入器](src/Assets/Importers/ModelImporter.cpp) 使用 cgltf 读取 glTF / GLB，使用 ufbx 读取 FBX。两条路径统一生成 `ImportedModel`，后续的序列化、碰撞网格构建和 GPU 上传共用同一套数据结构。

- **开发时复用派生数据**　Editor 和 Player 共享工程的[磁盘缓存](src/Assets/Cache/DerivedDataCache.cpp)。[模型缓存](src/Assets/Cache/ModelCache.cpp) 根据源文件内容、导入器版本和外部依赖清单判断是否需要重新导入。外部二进制缓冲区变化会使模型缓存失效，仅修改同一路径下的外部贴图像素则由[纹理缓存](src/Assets/Cache/TextureCache.cpp)处理。
- **离线构建内容包**　[Asset Cooker](src/Cooking/AssetCooker.cpp) 收集场景依赖，预处理模型、纹理和[物理碰撞数据](src/Physics/MeshCooker.cpp)。[纹理压缩](src/Assets/Textures/TextureCompressor.cpp)使用 Basis Universal 生成 BC4、BC5、BC7 数据。Player 通过 `Manifest.json` 加载内容包，无需访问原始模型和贴图。

## GPU 资源管理

[VMA](src/Renderer/Vulkan/VulkanAllocator.cpp) 负责 Vulkan 内存分配，引擎按资源类型管理共享范围和回收时机。

| 资源 | 共享与回收策略 |
| --- | --- |
| [几何](src/Renderer/Resources/GpuGeometry.cpp)与[纹理](src/Renderer/Resources/GpuTexture.cpp) | 跨模型共享相同资源，模型只持有引用，最后一个使用者释放后才回收。 |
| [材质描述符集](src/Renderer/Resources/GpuMaterials.cpp) | 在单个模型内，使用相同图像视图和采样器组合的材质复用描述符集，材质参数仍可独立变化。 |

**双帧在途时的延迟回收**　假设模型 A 和 B 共用一张纹理。卸载 A 时，上一帧的 GPU 命令可能仍在读取它。

1. [GpuModelCache](src/Renderer/Resources/GpuModel.cpp) 在准备绘制时记录 A 最后一次参与的提交序号。卸载时将 A 移入待回收集合，保留描述符集和共享资源引用。
2. [Renderer](src/Renderer/Renderer.cpp) 复用帧资源前等待 [Frame Fence](src/Renderer/Frame/FrameContext.cpp)，根据已完成的提交序号判断能否销毁 A 的描述符集并释放其引用。
3. 纹理缓存检查引用计数。只要 B 仍持有这张纹理，缓存就会保留它，直到所有模型都释放引用。

## 渲染架构

渲染器采用 **Clustered Forward**。每帧由 [Engine::render](src/Runtime/Engine.cpp) 提取模型、光源和插值后的变换，交给 [Renderer](src/Renderer/Renderer.cpp) 完成可见性计算、光源分簇与绘制队列构建。[RenderPipeline](src/Renderer/RenderPipeline.cpp) 按需注册 Pass，主线程录制并提交 Vulkan 命令，通过双帧在途让 CPU 与 GPU 重叠工作。

```mermaid
flowchart LR
    Queue[Render Queue] --> Shadows
    Queue --> Depth
    Queue --> Forward
    Shadows --> Forward
    Depth --> SSAO --> Forward
    Depth --> HiZ[Hi-Z] --> SSR --> Forward
    Forward --> HDR[HDR / 抗锯齿]
    HDR --> Metering
    HDR --> Bloom --> Post[Post-process]
    HDR --> Post
    Post --> Present
```

*主要渲染数据流。阴影缓存、场景内容和渲染设置决定本帧实际执行的 Pass。*

### Frame Graph

[Frame Graph](src/Renderer/FrameGraph/FrameGraph.cpp) 保留显式的 Pass 注册顺序，由各 Pass 声明纹理读写和用途。渲染功能只描述需要的资源，图负责处理以下三件事。

1. **裁剪**　从最终呈现、持久资源写入和读回等操作反向追踪依赖，跳过输出无人使用的 Pass。
2. **复用**　计算纹理首次和末次使用的位置，为生命周期不重叠、规格兼容的临时纹理复用[纹理池](src/Renderer/FrameGraph/TexturePool.cpp)中的分配。
3. **同步**　根据前后两次访问的管线阶段、访问类型和布局，生成 Vulkan Image Barrier 和 Layout Transition。

### GPU Driven Rendering

[绘制队列](src/Renderer/Scene/RenderQueue.cpp) 对不透明图元按视空间深度分桶（Z Bucket），从近到远绘制，让近处表面尽早写入深度，便于 Early-Z 剔除被遮挡的片元。桶内保留原始顺序，透明混合物体则按完整深度从远到近排序。

开启 GPU Driven 后，符合条件的不透明图元组成间接绘制批次，其余图元仍由 CPU 直接提交。两条路径共用绘制队列。

- [GPU 剔除](shaders/culling.slang) 用 Compute Shader 测试包围体与视锥，写入间接绘制命令的实例数。
- [命令压缩](shaders/compact.slang) 用组共享内存中的位掩码记录可见性。每个线程通过排他前缀和统计排在当前命令之前的可见命令数，据此确定写入位置。并行压缩后仍保留深度分桶顺序和原始 `firstInstance`。
- [批量绘制](src/Renderer/Passes/GeometryPass.cpp) 结合 Bindless 纹理和 GPU 材质参数表减少绑定切换，通过 Multi-Draw Indirect 提交。支持间接计数的设备可直接使用 GPU 写出的绘制数量。

### 光照与画面效果

| 模块 | 实现 |
| --- | --- |
| [Clustered Forward](src/Renderer/Lighting/LightClusters.cpp) | 将局部光源分配到视锥分簇，着色时只遍历当前分簇的光源。 |
| [阴影](src/Renderer/Lighting/Shadow.cpp) | 方向光支持最多四级 CSM，点光和聚光灯支持局部阴影。缓存未变化的阴影层，减少重复绘制。 |
| [PBR 与 IBL](shaders/lighting.slang) | 球谐漫反射、预过滤环境反射与 BRDF LUT，支持清漆、各向异性、虹彩和[透射](shaders/transmission.slang)。 |
| 屏幕空间效果 | SSAO、半分辨率 [SSR](src/Renderer/PostProcess/ScreenSpaceReflections.cpp)、分块 Hi-Z 加速，以及基于粗糙度的反射 Mipmap 采样。 |
| [抗锯齿与后处理](src/Renderer/PostProcess) | 支持 MSAA 和 [TAA](shaders/taa.slang)。TAA 利用[运动矢量](src/Renderer/Passes/MotionVectors.cpp)重投影并剔除无效历史样本。后处理包含自动曝光、Bloom、白平衡和 ACES 色调映射。 |

## 性能分析与评测

[CPU 计时](src/Renderer/Profiling/FrameProfile.h) 覆盖动画、层级变换、场景提取、渲染准备、命令录制和提交，单独记录等待 Frame Fence、获取交换链图像和呈现的耗时。[GPU Profiler](src/Renderer/Profiling/FrameProfiler.cpp) 通过 Vulkan 时间戳统计各 Pass 的开销。[Benchmark](src/Player/Benchmark.cpp) 按提交序号将延迟返回的 GPU 结果匹配到采样帧，排除预热帧。

[Performance 工程](samples/Performance) 提供三类测试场景。运行[性能测试](#独立运行与性能测试)后，可以用逐帧数据定位开销，再结合编辑器的调试视图检查画面。

| 场景 | 测试内容 | 观察重点 |
| --- | --- | --- |
| [Instancing](samples/Performance/Assets/Scenes/Instancing.kosmos) | 通过 glTF 的 `EXT_mesh_gpu_instancing` 批量绘制同一网格 | 对照 `triangles` 和 `meshDraws`，区分几何处理量与绘制调用次数。 |
| [ManyEntities](samples/Performance/Assets/Scenes/ManyEntities.kosmos) | 由场景层级管理独立模型实体 | 结合 `extractionMs`、`prepareMs` 和 `recordMs`，判断开销集中在场景提取、渲染准备还是命令录制。 |
| [ManyLights](samples/Performance/Assets/Scenes/ManyLights.kosmos) | 多个局部光源的照明范围重叠 | 在编辑器中用 Light Count 观察光源分布，结合 `pass.ForwardMs` 分析前向着色开销。 |

比较不同版本时，保持场景、相机、分辨率和渲染设置一致。用 P50 观察典型帧时间，用 P95 和 P99 检查慢帧，再回到 `frames.csv` 查看对应帧的 CPU 阶段和 GPU Pass。

## 构建与运行

仓库的 [CMake Presets](CMakePresets.json) 面向 Windows x64，构建和运行需要以下环境。

- Visual Studio 2026 的 C++ 桌面开发工作负载、CMake 4.2+ 和 Git。
- Vulkan SDK 1.3+，确保 `slangc` 位于 `PATH` 或 `%VULKAN_SDK%\Bin`。运行需要支持 Vulkan 1.3、动态渲染和 Synchronization 2 的显卡及驱动。
- 已完成 bootstrap 的 vcpkg，环境变量 `VCPKG_ROOT` 指向其根目录。配置时会按 [vcpkg.json](vcpkg.json) 安装依赖。

在 PowerShell 中执行以下命令。首次配置需要下载和编译依赖。也可将两个构建命令中的 `Release` 改为 `Debug`，此时程序位于 `build\Debug\bin\Debug`。

```powershell
git clone https://github.com/zhangtr02/KosmosEngine.git
cd KosmosEngine
cmake --preset Release
cmake --build --preset Release

$bin = ".\build\Release\bin\Release"
$project = ".\samples\Rendering\Rendering.kproject"
& "$bin\KosmosEditor.exe"
```

在编辑器中选择 **File → Open Project...**，打开 `samples\Rendering\Rendering.kproject`。默认场景为 Materials。可通过 Scene 面板切换场景，在视口的 **Lit** 菜单查看材质、光照和中间缓冲，点击顶部 **Play** 进入运行模式。

### 独立运行与性能测试

在同一 PowerShell 会话中使用前面定义的 `$bin` 和 `$project`。第一条命令打开动画场景，关闭 Player 后依次运行三个性能场景。

```powershell
& "$bin\KosmosPlayer.exe" $project --scene res://Scenes/Animation.kosmos

$perf = ".\samples\Performance\Performance.kproject"
foreach ($scene in "Instancing", "ManyEntities", "ManyLights") {
    & "$bin\KosmosPlayer.exe" $perf --scene "res://Scenes/$scene.kosmos" --benchmark --warmup 150 --frames 600
    if ($LASTEXITCODE -ne 0) {throw "Benchmark failed for $scene"}
}
```

每次测试在 `samples/Performance/.kosmos/Benchmarks/` 下创建独立目录。可用 `--aa` 指定 `off`、`2x`、`4x` 或 `taa`。

- **`frames.csv`** 包含逐帧 CPU 分阶段耗时、GPU Pass 时间、绘制调用数、三角形数和内存统计。`usedBytes` 与 `reservedBytes` 分别表示 VMA 在各内存堆的已分配字节数与预留块大小。驱动提供预算信息时，另记设备本地内存用量估计值和预算。
- **`summary.json`** 记录硬件、渲染配置，以及帧时间、CPU / GPU 耗时、各 Pass 和内存指标的均值与 P50 / P95 / P99。只对实际执行且有计时结果的 Pass 采样。

### 构建独立内容

输出目录需为空或尚未创建，且位于工程的 `Assets` 之外。加载 Cooked 纹理需要显卡支持 BC 压缩。

```powershell
& "$bin\KosmosCooker.exe" $project --output .\out\Rendering
& "$bin\KosmosPlayer.exe" .\out\Rendering\Manifest.json
```

## 示例工程

| 工程 | 推荐场景 | 可以观察什么 |
| --- | --- | --- |
| [Rendering](samples/Rendering) | Materials、Animation | 对比金属度、粗糙度和扩展材质，切换法线、SSR 置信度与速度视图。 |
| [Performance](samples/Performance) | Instancing、ManyEntities、ManyLights | [分析实例化、独立实体与多光源场景的渲染开销](#性能分析与评测)。 |
| [Physics](samples/Physics) | Playground、RigidBodies、Collisions、Character、Platforms | 在 **Debug → Physics** 显示碰撞体，Play 时用 **Ctrl + 左键** 施加冲量，观察刚体和移动平台交互。 |

## 参考与资产来源

渲染架构与着色算法参考 [Filament](https://github.com/google/filament)，场景、物理与资产工作流参考 [Godot](https://github.com/godotengine/godot) 和 Unreal Engine。第三方依赖见 [vcpkg 清单](vcpkg.json)、[ufbx](3rdparty/ufbx/LICENSE) 和 [Lucide](3rdparty/lucide/LICENSE)。

封面使用 Amazon Lumberyard 的 [Bistro 场景](https://developer.nvidia.com/orca/amazon-lumberyard-bistro)（ORCA，2017，[CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)），灯光与画面由 KosmosEngine 渲染。默认环境图为 HDRI Haven 的 San Giuseppe Bridge。

渲染示例包含 [Khronos glTF Sample Assets](https://github.com/KhronosGroup/glTF-Sample-Assets)。编辑器截图中的 Carbon Fibre 由 Eric Chadwick 制作（Wayfair），Iridescence Abalone 由 Abby Crawford 和 Eric Chadwick 制作，均采用 [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)。Clearcoat Wicker 由 Eric Chadwick 制作，采用 CC0。各模型的署名和许可见[模型目录](samples/Rendering/Assets/Models)中的 `metadata.json` 与 `LICENSE.md`。
