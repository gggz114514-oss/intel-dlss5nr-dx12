param(
    [switch]$SelfTestXaml,
    [string]$SelfTestBundle = '',
    [switch]$SelfTestPlayerSetup
)

$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot

Add-Type -AssemblyName PresentationFramework, PresentationCore, WindowsBase, System.Windows.Forms

try {
. (Join-Path $here 'Game-Scanner.ps1')

function Get-ExeBits([string]$path) {
    try {
        $b = [System.IO.File]::ReadAllBytes($path)
        if ($b.Length -lt 64 -or $b[0] -ne 0x4d -or $b[1] -ne 0x5a) { return 0 }
        $pe = [BitConverter]::ToInt32($b, 0x3C)
        if ($pe -lt 0 -or ($pe + 6) -gt $b.Length -or [BitConverter]::ToUInt32($b, $pe) -ne 0x4550) { return 0 }
        switch ([BitConverter]::ToUInt16($b, $pe + 4)) {
            0x8664 { return 64 }
            0x014C { return 32 }
        }
    } catch { }
    return 0
}

$xaml = @'
<Window xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation"
        xmlns:x="http://schemas.microsoft.com/winfx/2006/xaml"
        Title="Intel NR Suite 统一管理器（Intel Arc 通用版）"
        Width="1180" Height="780" MinWidth="980" MinHeight="640"
        WindowStartupLocation="CenterScreen"
        Background="#11151D" Foreground="#E5E9F0"
        FontFamily="Microsoft YaHei UI, Segoe UI">
    <Window.Resources>
        <Style TargetType="Button">
            <Setter Property="Background" Value="#232B3A"/>
            <Setter Property="Foreground" Value="#E5E9F0"/>
            <Setter Property="BorderBrush" Value="#364156"/>
            <Setter Property="BorderThickness" Value="1"/>
            <Setter Property="Padding" Value="12,6"/>
            <Setter Property="Cursor" Value="Hand"/>
            <Setter Property="Template">
                <Setter.Value>
                    <ControlTemplate TargetType="Button">
                        <Border Background="{TemplateBinding Background}" BorderBrush="{TemplateBinding BorderBrush}"
                                BorderThickness="{TemplateBinding BorderThickness}" CornerRadius="5" Padding="{TemplateBinding Padding}">
                            <ContentPresenter HorizontalAlignment="Center" VerticalAlignment="Center"/>
                        </Border>
                        <ControlTemplate.Triggers>
                            <Trigger Property="IsMouseOver" Value="True">
                                <Setter Property="Background" Value="#2E394D"/>
                            </Trigger>
                            <Trigger Property="IsEnabled" Value="False">
                                <Setter Property="Opacity" Value="0.45"/>
                            </Trigger>
                        </ControlTemplate.Triggers>
                    </ControlTemplate>
                </Setter.Value>
            </Setter>
        </Style>
        <Style x:Key="AccentBtn" TargetType="Button" BasedOn="{StaticResource {x:Type Button}}">
            <Setter Property="Background" Value="#0068B5"/>
            <Setter Property="BorderBrush" Value="#2589D8"/>
            <Setter Property="Foreground" Value="#FFFFFF"/>
            <Setter Property="FontWeight" Value="SemiBold"/>
        </Style>
        <Style x:Key="DangerBtn" TargetType="Button" BasedOn="{StaticResource {x:Type Button}}">
            <Setter Property="Background" Value="#4B2229"/>
            <Setter Property="BorderBrush" Value="#7A3642"/>
        </Style>
        <Style TargetType="TextBox">
            <Setter Property="Background" Value="#181D28"/>
            <Setter Property="Foreground" Value="#E5E9F0"/>
            <Setter Property="BorderBrush" Value="#364156"/>
            <Setter Property="BorderThickness" Value="1"/>
            <Setter Property="Padding" Value="6,4"/>
            <Setter Property="CaretBrush" Value="#E5E9F0"/>
        </Style>
        <Style TargetType="ComboBox">
            <Setter Property="Background" Value="#181D28"/>
            <Setter Property="Foreground" Value="#E5E9F0"/>
            <Setter Property="BorderBrush" Value="#364156"/>
            <Setter Property="Padding" Value="6,4"/>
        </Style>
        <Style TargetType="TabControl">
            <Setter Property="Background" Value="#151A24"/>
            <Setter Property="BorderBrush" Value="#2A3344"/>
        </Style>
        <Style TargetType="TabItem">
            <Setter Property="Background" Value="#181E2A"/>
            <Setter Property="Foreground" Value="#9AA5B8"/>
            <Setter Property="Padding" Value="16,8"/>
            <Setter Property="FontSize" Value="13"/>
            <Setter Property="Template">
                <Setter.Value>
                    <ControlTemplate TargetType="TabItem">
                        <Border x:Name="Bd" Background="{TemplateBinding Background}" BorderBrush="#2A3344" BorderThickness="1,1,1,0" CornerRadius="6,6,0,0" Margin="0,0,4,0" Padding="{TemplateBinding Padding}">
                            <ContentPresenter ContentSource="Header"/>
                        </Border>
                        <ControlTemplate.Triggers>
                            <Trigger Property="IsSelected" Value="True">
                                <Setter TargetName="Bd" Property="Background" Value="#0068B5"/>
                                <Setter Property="Foreground" Value="#FFFFFF"/>
                                <Setter Property="FontWeight" Value="SemiBold"/>
                            </Trigger>
                        </ControlTemplate.Triggers>
                    </ControlTemplate>
                </Setter.Value>
            </Setter>
        </Style>
        <Style TargetType="DataGrid">
            <Setter Property="Background" Value="#151A24"/>
            <Setter Property="Foreground" Value="#E5E9F0"/>
            <Setter Property="BorderBrush" Value="#2A3344"/>
            <Setter Property="RowBackground" Value="#181D28"/>
            <Setter Property="AlternatingRowBackground" Value="#1D2330"/>
            <Setter Property="GridLinesVisibility" Value="Horizontal"/>
            <Setter Property="HorizontalGridLinesBrush" Value="#242C3B"/>
            <Setter Property="HeadersVisibility" Value="Column"/>
            <Setter Property="AutoGenerateColumns" Value="False"/>
            <Setter Property="IsReadOnly" Value="True"/>
            <Setter Property="SelectionMode" Value="Single"/>
            <Setter Property="CanUserAddRows" Value="False"/>
        </Style>
        <Style TargetType="DataGridColumnHeader">
            <Setter Property="Background" Value="#202736"/>
            <Setter Property="Foreground" Value="#B8C4D8"/>
            <Setter Property="Padding" Value="8,7"/>
            <Setter Property="BorderBrush" Value="#2E374B"/>
            <Setter Property="BorderThickness" Value="0,0,1,1"/>
            <Setter Property="FontWeight" Value="SemiBold"/>
        </Style>
        <Style TargetType="DataGridRow">
            <Setter Property="Padding" Value="2"/>
            <Style.Triggers>
                <Trigger Property="IsSelected" Value="True">
                    <Setter Property="Background" Value="#1D446E"/>
                    <Setter Property="Foreground" Value="#FFFFFF"/>
                </Trigger>
            </Style.Triggers>
        </Style>
    </Window.Resources>

    <Grid Margin="14">
        <Grid.RowDefinitions>
            <RowDefinition Height="Auto"/>
            <RowDefinition Height="*"/>
            <RowDefinition Height="145"/>
        </Grid.RowDefinitions>

        <!-- Header -->
        <Border Grid.Row="0" Background="#171C27" BorderBrush="#2A3344" BorderThickness="1" CornerRadius="8" Padding="14,10" Margin="0,0,0,10">
            <Grid>
                <Grid.ColumnDefinitions>
                    <ColumnDefinition Width="*"/>
                    <ColumnDefinition Width="Auto"/>
                </Grid.ColumnDefinitions>
                <StackPanel Grid.Column="0">
                    <TextBlock Text="Intel NR Suite 统一增强管理器" FontSize="18" FontWeight="Bold" Foreground="#FFFFFF"/>
                    <StackPanel Orientation="Horizontal" Margin="0,4,0,0">
                        <TextBlock x:Name="TxtGpuInfo" Text="正在探测显卡适配器..." Foreground="#8CB4E8" FontSize="12"/>
                        <TextBlock Text="  |  " Foreground="#4A5568" FontSize="12"/>
                        <TextBlock x:Name="TxtCacheSummary" Text="正在检查包内依赖缓存..." Foreground="#9AE6B4" FontSize="12"/>
                    </StackPanel>
                </StackPanel>
                <StackPanel Grid.Column="1" Orientation="Horizontal" VerticalAlignment="Center">
                    <Button x:Name="BtnLaunchVideoPlayer" Content="增强视频播放器 (MPC-HC)" Style="{StaticResource AccentBtn}" Margin="0,0,8,0"/>
                    <Button x:Name="BtnOptiWiki" Content="OptiScaler 兼容表" Margin="0,0,6,0"/>
                    <Button x:Name="BtnReShadeDocs" Content="ReShade 兼容说明" Margin="0,0,6,0"/>
                    <Button x:Name="BtnOpenPkg" Content="打开套件目录"/>
                </StackPanel>
            </Grid>
        </Border>

        <!-- Main Tabs -->
        <TabControl x:Name="MainTabs" Grid.Row="1" Margin="0,0,0,10">
            <!-- Tab 1: Game Library -->
            <TabItem Header="游戏库扫描与一键部署">
                <Grid Margin="10">
                    <Grid.RowDefinitions>
                        <RowDefinition Height="Auto"/>
                        <RowDefinition Height="*"/>
                        <RowDefinition Height="Auto"/>
                    </Grid.RowDefinitions>

                    <Grid Grid.Row="0" Margin="0,0,0,8">
                        <Grid.ColumnDefinitions>
                            <ColumnDefinition Width="Auto"/>
                            <ColumnDefinition Width="*"/>
                            <ColumnDefinition Width="Auto"/>
                        </Grid.ColumnDefinitions>
                        <StackPanel Grid.Column="0" Orientation="Horizontal">
                            <Button x:Name="BtnScan" Content="扫描游戏/播放器" Style="{StaticResource AccentBtn}" Margin="0,0,6,0"/>
                            <Button x:Name="BtnSyncCompat" Content="同步官网兼容库" Margin="0,0,6,0" ToolTip="从 OptiScaler GitHub Wiki 与 ReShade (PCGamingWiki) 同步最新游戏兼容数据库"/>
                            <Button x:Name="BtnAddExe" Content="添加 EXE" Margin="0,0,6,0"/>
                            <Button x:Name="BtnAddDir" Content="添加目录" Margin="0,0,10,0"/>
                        </StackPanel>
                        <TextBox x:Name="TxtSearch" Grid.Column="1" VerticalContentAlignment="Center" ToolTip="按名称或路径筛选" Margin="0,0,10,0"/>
                        <StackPanel Grid.Column="2" Orientation="Horizontal" VerticalAlignment="Center">
                            <TextBlock Text="OptiScaler：" VerticalAlignment="Center" Margin="0,0,6,0" Foreground="#B8C4D8"/>
                            <ComboBox x:Name="CmbVariant" Width="210" SelectedIndex="0" Foreground="#11151D">
                                <ComboBoxItem Tag="custom" Content="定制版（支持 Intel NR+SR+FG）"/>
                                <ComboBoxItem Tag="official" Content="官方版（仅 SR+FG）"/>
                            </ComboBox>
                        </StackPanel>
                    </Grid>

                    <DataGrid x:Name="GridGames" Grid.Row="1" Margin="0,0,0,8">
                        <DataGrid.RowStyle>
                            <Style TargetType="DataGridRow" BasedOn="{StaticResource {x:Type DataGridRow}}">
                                <Style.Triggers>
                                    <DataTrigger Binding="{Binding HasAntiCheat}" Value="True">
                                        <Setter Property="Background" Value="#3B1F24"/>
                                        <Setter Property="Foreground" Value="#FBD38D"/>
                                    </DataTrigger>
                                    <Trigger Property="IsSelected" Value="True">
                                        <Setter Property="Background" Value="#1D446E"/>
                                        <Setter Property="Foreground" Value="#FFFFFF"/>
                                    </Trigger>
                                </Style.Triggers>
                            </Style>
                        </DataGrid.RowStyle>
                        <DataGrid.Columns>
                            <DataGridTextColumn Header="程序名称" Binding="{Binding Name}" Width="190"/>
                            <DataGridTextColumn Header="来源" Binding="{Binding Source}" Width="85"/>
                            <DataGridTextColumn Header="API / 位数" Binding="{Binding ApiText}" Width="120"/>
                            <DataGridTextColumn Header="原生超分" Binding="{Binding UpscalerText}" Width="105"/>
                            <DataGridTextColumn Header="反作弊" Binding="{Binding AntiCheatText}" Width="100"/>
                            <DataGridTextColumn Header="推荐路线" Binding="{Binding RecommendedRoute}" Width="85"/>
                            <DataGridTextColumn Header="判定依据" Binding="{Binding RecommendReason}" Width="240"/>
                            <DataGridTextColumn Header="部署状态" Binding="{Binding InstallState}" Width="135"/>
                        </DataGrid.Columns>
                    </DataGrid>

                    <Border Grid.Row="2" Background="#1A202C" BorderBrush="#2A3344" BorderThickness="1" CornerRadius="6" Padding="10">
                        <Grid>
                            <Grid.RowDefinitions>
                                <RowDefinition Height="Auto"/>
                                <RowDefinition Height="Auto"/>
                                <RowDefinition Height="Auto"/>
                            </Grid.RowDefinitions>
                            <TextBlock x:Name="TxtSelectedTarget" Grid.Row="0" Text="请从上方列表选择游戏或播放器，或点击 [添加 EXE]" Foreground="#CBD5E0" FontSize="12" TextTrimming="CharacterEllipsis" Margin="0,0,0,6"/>
                            <Border x:Name="BannerAntiCheat" Grid.Row="1" Background="#4A1D24" BorderBrush="#E53E3E" BorderThickness="1" CornerRadius="4" Padding="8,5" Margin="0,0,0,6" Visibility="Collapsed">
                                <TextBlock x:Name="TxtAntiCheatWarn" Foreground="#FEB2B2" FontWeight="SemiBold" FontSize="12" TextWrapping="Wrap"/>
                            </Border>
                            <DockPanel Grid.Row="2" LastChildFill="False">
                                <StackPanel DockPanel.Dock="Left" Orientation="Horizontal" VerticalAlignment="Center">
                                    <TextBlock Text="安装路线：" VerticalAlignment="Center" Margin="0,0,6,0"/>
                                    <ComboBox x:Name="CmbRoute" Width="215" SelectedIndex="0" Foreground="#11151D" Margin="0,0,6,0">
                                        <ComboBoxItem Tag="optiscaler" Content="optiscaler（原生 DX12 + OptiScaler）"/>
                                        <ComboBoxItem Tag="reshade" Content="reshade（DX10/11/12 + 播放器 -> OptiHost）"/>
                                        <ComboBoxItem Tag="vulkan" Content="vulkan（ReShade Vulkan Layer -> OptiHost）"/>
                                        <ComboBoxItem Tag="dx9" Content="dx9（DXVK + Vulkan + ReShade 32/64位）"/>
                                        <ComboBoxItem Tag="capture" Content="capture（板块3 便携OBS/WGC 零注入）"/>
                                    </ComboBox>
                                    <ComboBox x:Name="CmbProxyDll" Width="120" SelectedIndex="0" Foreground="#11151D" Margin="0,0,6,0" ToolTip="仅对 optiscaler 路线生效：自动按官方兼容表与静态 PE 导入表选择代理 DLL，也可手动切换其他标准代理名">
                                        <ComboBoxItem Tag="auto" Content="代理: 自动"/>
                                        <ComboBoxItem Tag="dxgi.dll" Content="dxgi.dll"/>
                                        <ComboBoxItem Tag="winmm.dll" Content="winmm.dll"/>
                                        <ComboBoxItem Tag="d3d12.dll" Content="d3d12.dll"/>
                                        <ComboBoxItem Tag="version.dll" Content="version.dll"/>
                                        <ComboBoxItem Tag="winhttp.dll" Content="winhttp.dll"/>
                                        <ComboBoxItem Tag="dbghelp.dll" Content="dbghelp.dll"/>
                                        <ComboBoxItem Tag="wininet.dll" Content="wininet.dll"/>
                                    </ComboBox>
                                    <ComboBox x:Name="CmbNrBackend" Width="112" SelectedIndex="0" Foreground="#11151D" Margin="0,0,6,0" ToolTip="仅检测到 B390 (DEV_B080) 时自动切至 B390 专属后端，其他显卡保持标准 BMG 基线">
                                        <ComboBoxItem Tag="auto" Content="后端: 自动"/>
                                        <ComboBoxItem Tag="default" Content="后端: 标准BMG"/>
                                        <ComboBoxItem Tag="b390" Content="后端: B390隔离"/>
                                    </ComboBox>
                                    <CheckBox x:Name="ChkEnableUiMask" Content="REST遮罩" IsChecked="False" VerticalAlignment="Center" Margin="0,0,8,0" ToolTip="可选实验项：仅对64位 DX10/11/12 启用 REST UI遮罩，32位/Vulkan/播放器自动跳过以免闪退"/>
                                    <Button x:Name="BtnInstall" Content="一键安装 / 更新" Style="{StaticResource AccentBtn}" Margin="0,0,6,0"/>
                                    <Button x:Name="BtnUninstall" Content="卸载还原" Style="{StaticResource DangerBtn}" Margin="0,0,6,0"/>
                                    <Button x:Name="BtnCleanLegacy" Content="清理外部/旧Mod" Style="{StaticResource DangerBtn}" Margin="0,0,6,0" ToolTip="将目录中残留的旧版 OptiScaler / ReShade / v0.8 Mod 文件安全移入时间戳备份目录"/>
                                </StackPanel>
                                <StackPanel DockPanel.Dock="Right" Orientation="Horizontal">
                                    <Button x:Name="BtnLaunchTarget" Content="启动目标" Margin="0,0,6,0"/>
                                    <Button x:Name="BtnOpenDir" Content="打开目录" Margin="0,0,6,0"/>
                                    <Button x:Name="BtnCollectLogs" Content="收集日志"/>
                                </StackPanel>
                            </DockPanel>
                        </Grid>
                    </Border>
                </Grid>
            </TabItem>

            <!-- Tab 2: Dependency Center -->
            <TabItem Header="依赖下载引导与本地缓存">
                <Grid Margin="10">
                    <Grid.RowDefinitions>
                        <RowDefinition Height="Auto"/>
                        <RowDefinition Height="*"/>
                        <RowDefinition Height="Auto"/>
                    </Grid.RowDefinitions>
                    <Border Grid.Row="0" Background="#1A202C" BorderBrush="#2A3344" BorderThickness="1" CornerRadius="6" Padding="10" Margin="0,0,0,8">
                        <TextBlock Text="纯净发版包不含任何外部开源/闭源二进制或模型权重。支持单文件导入（.dll / .zip / .7z / .tar.gz / .fx），也支持一键导入社区整理好的完整依赖合集包或文件夹，全部自动校验并缓存进本包，一次导入后续免问。" TextWrapping="Wrap" Foreground="#CBD5E0" FontSize="12"/>
                    </Border>
                    <DataGrid x:Name="GridDeps" Grid.Row="1" Margin="0,0,0,8">
                        <DataGrid.Columns>
                            <DataGridTextColumn Header="组件 ID" Binding="{Binding IdDisplay}" Width="145"/>
                            <DataGridTextColumn Header="名称" Binding="{Binding Label}" Width="210"/>
                            <DataGridTextColumn Header="架构" Binding="{Binding ArchText}" Width="60"/>
                            <DataGridTextColumn Header="状态" Binding="{Binding StatusText}" Width="140"/>
                            <DataGridTextColumn Header="适用路线与说明" Binding="{Binding Purpose}" Width="500"/>
                        </DataGrid.Columns>
                    </DataGrid>
                    <DockPanel Grid.Row="2" LastChildFill="False">
                        <StackPanel DockPanel.Dock="Left" Orientation="Horizontal">
                            <Button x:Name="BtnImportBundleArchive" Content="一键导入依赖合集包 (.zip / .7z)" Style="{StaticResource AccentBtn}" Margin="0,0,6,0"/>
                            <Button x:Name="BtnImportBundleFolder" Content="从目录批量导入" Margin="0,0,10,0"/>
                            <Button x:Name="BtnImportDep" Content="导入选中项" Margin="0,0,6,0"/>
                            <Button x:Name="BtnOpenDepUrl" Content="打开下载页" Margin="0,0,6,0"/>
                            <Button x:Name="BtnRefreshDeps" Content="刷新状态"/>
                        </StackPanel>
                        <TextBlock x:Name="TxtDepHint" DockPanel.Dock="Right" VerticalAlignment="Center" Foreground="#8CB4E8" FontSize="12" Text="支持单项或整包自动识别导入"/>
                    </DockPanel>
                </Grid>
            </TabItem>

            <!-- Tab 3: Capture & Host Defaults -->
            <TabItem Header="板块 3 外部捕获与默认设置">
                <Grid Margin="14">
                    <Grid.RowDefinitions>
                        <RowDefinition Height="Auto"/>
                        <RowDefinition Height="Auto"/>
                        <RowDefinition Height="*"/>
                    </Grid.RowDefinitions>
                    <Border Grid.Row="0" Background="#1A202C" BorderBrush="#2A3344" BorderThickness="1" CornerRadius="6" Padding="12" Margin="0,0,0,12">
                        <DockPanel>
                            <StackPanel DockPanel.Dock="Left">
                                <TextBlock Text="便携 OBS（默认主力）+ WGC（兜底）+ Magpie 自适应帧同步 + AMD FidelityFX 光流" FontWeight="SemiBold" Foreground="#FFFFFF"/>
                                <TextBlock Text="外部捕获不注入源程序。高分游戏请保持源渲染尺寸（禁止用 OBS 缩糊）；仅已拉伸的低分视频才设 InputHeight=720/1080。" Foreground="#A0AEC0" FontSize="12" Margin="0,4,0,0"/>
                            </StackPanel>
                            <Button x:Name="BtnOpenCaptureLauncher" DockPanel.Dock="Right" Content="打开外部捕获窗口选择器 (OptiHostLauncher)" Style="{StaticResource AccentBtn}" VerticalAlignment="Center"/>
                        </DockPanel>
                    </Border>

                    <Border Grid.Row="1" Background="#171C27" BorderBrush="#2A3344" BorderThickness="1" CornerRadius="6" Padding="14">
                        <Grid>
                            <Grid.ColumnDefinitions>
                                <ColumnDefinition Width="170"/>
                                <ColumnDefinition Width="220"/>
                                <ColumnDefinition Width="40"/>
                                <ColumnDefinition Width="170"/>
                                <ColumnDefinition Width="220"/>
                            </Grid.ColumnDefinitions>
                            <Grid.RowDefinitions>
                                <RowDefinition Height="36"/>
                                <RowDefinition Height="36"/>
                                <RowDefinition Height="36"/>
                                <RowDefinition Height="36"/>
                                <RowDefinition Height="36"/>
                                <RowDefinition Height="Auto"/>
                            </Grid.RowDefinitions>

                            <TextBlock Grid.Row="0" Grid.Column="0" Text="源类型 (SourceKind)：" VerticalAlignment="Center"/>
                            <ComboBox x:Name="CmbCapSourceKind" Grid.Row="0" Grid.Column="1" VerticalAlignment="Center" Foreground="#11151D">
                                <ComboBoxItem Tag="window" Content="window（游戏/普通窗口，禁止缩窗）"/>
                                <ComboBoxItem Tag="video" Content="video（低分视频源允许缩回原尺寸）"/>
                            </ComboBox>

                            <TextBlock Grid.Row="0" Grid.Column="3" Text="视频缩回高度：" VerticalAlignment="Center"/>
                            <ComboBox x:Name="CmbCapInputHeight" Grid.Row="0" Grid.Column="4" VerticalAlignment="Center" Foreground="#11151D">
                                <ComboBoxItem Tag="0" Content="0（1:1 原尺寸捕获）"/>
                                <ComboBoxItem Tag="720" Content="720（仅限 video 源）"/>
                                <ComboBoxItem Tag="1080" Content="1080（仅限 video 源）"/>
                            </ComboBox>

                            <TextBlock Grid.Row="1" Grid.Column="0" Text="跟随源帧率 (FollowSource)：" VerticalAlignment="Center"/>
                            <CheckBox x:Name="ChkFollowSource" Grid.Row="1" Grid.Column="1" VerticalAlignment="Center" Foreground="#E5E9F0" Content="启用事件驱动跟随源节奏"/>

                            <TextBlock Grid.Row="1" Grid.Column="3" Text="自定义基帧率 (15..360)：" VerticalAlignment="Center"/>
                            <TextBox x:Name="TxtFrameRate" Grid.Row="1" Grid.Column="4" VerticalAlignment="Center"/>

                            <TextBlock Grid.Row="2" Grid.Column="0" Text="节拍模式 (Pacing)：" VerticalAlignment="Center"/>
                            <ComboBox x:Name="CmbPacing" Grid.Row="2" Grid.Column="1" VerticalAlignment="Center" Foreground="#11151D">
                                <ComboBoxItem Tag="0" Content="0 - Front Edge（最稳帧时）"/>
                                <ComboBoxItem Tag="1" Content="1 - Async（抓帧前卡点）"/>
                            </ComboBox>

                            <TextBlock Grid.Row="2" Grid.Column="3" Text="重复帧检测 (Duplicate)：" VerticalAlignment="Center"/>
                            <ComboBox x:Name="CmbDuplicate" Grid.Row="2" Grid.Column="4" VerticalAlignment="Center" Foreground="#11151D">
                                <ComboBoxItem Tag="0" Content="0 - Never（Magpie 默认）"/>
                                <ComboBoxItem Tag="1" Content="1 - Dynamic（动态抽查）"/>
                                <ComboBoxItem Tag="2" Content="2 - Always（逐帧比对）"/>
                            </ComboBox>

                            <TextBlock Grid.Row="3" Grid.Column="0" Text="0.5秒空闲缓存重绘：" VerticalAlignment="Center"/>
                            <CheckBox x:Name="ChkIdleRedraw" Grid.Row="3" Grid.Column="1" VerticalAlignment="Center" Foreground="#E5E9F0" Content="源静止超0.5s重绘终帧保菜单流畅"/>

                            <TextBlock Grid.Row="3" Grid.Column="3" Text="空闲重绘帧率 (IdleRate)：" VerticalAlignment="Center"/>
                            <TextBox x:Name="TxtIdleRate" Grid.Row="3" Grid.Column="4" VerticalAlignment="Center"/>

                            <CheckBox x:Name="ChkXellPacing" Grid.Row="4" Grid.Column="0" Grid.ColumnSpan="2" VerticalAlignment="Center" Foreground="#E5E9F0" Content="XeLL 接管限帧时让出宿主节奏 (XeLLOwnsPacing)"/>
                            <CheckBox x:Name="ChkRtssSync" Grid.Row="4" Grid.Column="3" Grid.ColumnSpan="2" VerticalAlignment="Center" Foreground="#E5E9F0" Content="自定义基帧率时联动 RTSS 同步限帧 (RTSSSync)"/>

                            <StackPanel Grid.Row="5" Grid.Column="0" Grid.ColumnSpan="5" Orientation="Horizontal" Margin="0,12,0,0">
                                <Button x:Name="BtnSaveCapture" Content="保存捕获默认配置 (config\capture_defaults.ini)" Style="{StaticResource AccentBtn}"/>
                            </StackPanel>
                        </Grid>
                    </Border>
                </Grid>
            </TabItem>
        </TabControl>

        <!-- Bottom Log -->
        <Border Grid.Row="2" Background="#0D1017" BorderBrush="#2A3344" BorderThickness="1" CornerRadius="6" Padding="8">
            <TextBox x:Name="TxtLog" IsReadOnly="True" VerticalScrollBarVisibility="Auto" HorizontalScrollBarVisibility="Auto"
                     TextWrapping="Wrap" BorderThickness="0" Background="Transparent" FontFamily="Consolas, Microsoft YaHei UI" FontSize="12"/>
        </Border>
    </Grid>
</Window>
'@

$reader = New-Object System.Xml.XmlNodeReader ([xml]$xaml)
$window = [System.Windows.Markup.XamlReader]::Load($reader)

$controls = @{}
foreach ($n in @(
    'TxtGpuInfo','TxtCacheSummary','BtnLaunchVideoPlayer','BtnOptiWiki','BtnReShadeDocs','BtnOpenPkg','MainTabs',
    'BtnScan','BtnSyncCompat','BtnAddExe','BtnAddDir','TxtSearch','CmbVariant','GridGames','TxtSelectedTarget',
    'BannerAntiCheat','TxtAntiCheatWarn','CmbRoute','CmbProxyDll','CmbNrBackend','ChkEnableUiMask','BtnInstall','BtnUninstall','BtnCleanLegacy','BtnLaunchTarget','BtnOpenDir','BtnCollectLogs',
    'GridDeps','BtnImportBundleArchive','BtnImportBundleFolder','BtnImportDep','BtnOpenDepUrl','BtnRefreshDeps','TxtDepHint',
    'BtnOpenCaptureLauncher','CmbCapSourceKind','CmbCapInputHeight','ChkFollowSource','TxtFrameRate',
    'CmbPacing','CmbDuplicate','ChkIdleRedraw','TxtIdleRate','ChkXellPacing','ChkRtssSync','BtnSaveCapture','TxtLog'
)) {
    $ctrl = $window.FindName($n)
    if (-not $ctrl) { throw "Missing WPF control: $n" }
    $controls[$n] = $ctrl
}

$customTargetsFile = Join-Path $here 'config\manager-custom-targets.json'
$script:customTargets = @()
if (Test-Path -LiteralPath $customTargetsFile -PathType Leaf) {
    try {
        $loaded = Get-Content -Raw -LiteralPath $customTargetsFile -Encoding UTF8 | ConvertFrom-Json
        $script:customTargets = @($loaded)
    } catch { }
}
$script:allTargets = @()

function Append-Log([string]$msg) {
    $stamp = Get-Date -Format 'HH:mm:ss'
    $controls['TxtLog'].AppendText("[$stamp] $msg`r`n")
    $controls['TxtLog'].ScrollToEnd()
}

function Load-ImporterScope([ref]$stateOut) {
    $s = [pscustomobject]@{
        here = $here
        sources = Get-Content -Raw -LiteralPath (Join-Path $here 'deps\deps-sources.json') -Encoding UTF8 | ConvertFrom-Json
        modelFiles = Get-Content -Raw -LiteralPath (Join-Path $here 'deps\model-files.json') -Encoding UTF8 | ConvertFrom-Json
    }
    $stateOut.Value = $s
}

function Test-LocalDepReady([string]$id, [int]$arch = 64) {
    $sources = Get-Content -Raw -LiteralPath (Join-Path $here 'deps\deps-sources.json') -Encoding UTF8 | ConvertFrom-Json
    $entry = @($sources.dependencies | Where-Object { $_.id -eq $id })
    if ($entry.Count -ne 1) { return $false }
    $e = $entry[0]
    if (-not $e.cache) { return $false }
    $rel = $e.cache.Replace('{bits}', [string]$arch)
    $root = Join-Path $here $rel
    if (-not (Test-Path -LiteralPath $root -PathType Container)) { return $false }
    foreach ($file in $e.files) {
        $name = $file.name.Replace('{bits}', [string]$arch)
        $path = Join-Path $root $name
        if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { return $false }
        $needBits = if ($file.bits -eq 'target') { $arch } else { [int]$file.bits }
        if ($needBits -and (Get-ExeBits $path) -ne $needBits) { return $false }
    }
    return $true
}

function Test-LocalNrReady {
    $nrDir = Join-Path $here 'nr-intel'
    $fullCold = Join-Path $nrDir 'full\assets\cold'
    $smallCold = Join-Path $nrDir 'small\assets\cold'
    $fullReady = (Test-Path -LiteralPath $fullCold -PathType Container) -and (@(Get-ChildItem -LiteralPath $fullCold -File -ErrorAction SilentlyContinue).Count -ge 150)
    $smallReady = (Test-Path -LiteralPath $smallCold -PathType Container) -and (@(Get-ChildItem -LiteralPath $smallCold -File -ErrorAction SilentlyContinue).Count -ge 70)
    return [pscustomobject]@{ Full = $fullReady; Small = $smallReady }
}

function Refresh-HeaderGpuAndCache {
    $gpus = @()
    try {
        $gpus = @(Get-CimInstance Win32_VideoController -ErrorAction Stop)
        $intel = @($gpus | Where-Object { $_.PNPDeviceID -match 'VEN_8086' -or $_.Name -match 'Intel' })
        if ($intel.Count) {
            $g = $intel[0]
            $controls['TxtGpuInfo'].Text = "适配器: $($g.Name) (驱动 $($g.DriverVersion))"
        } elseif ($gpus.Count) {
            $g = $gpus[0]
            $controls['TxtGpuInfo'].Text = "适配器: $($g.Name) (未检测到 0x8086 Intel 适配器)"
        } else {
            $controls['TxtGpuInfo'].Text = '未检测到显卡信息'
        }
    } catch {
        $controls['TxtGpuInfo'].Text = '显卡能力将在运行时动态探测'
    }

    $preference = [string]$controls['CmbNrBackend'].SelectedItem.Tag
    $profile = Resolve-NrBackendProfile $here $preference -Adapters $gpus -WarningAction SilentlyContinue
    $backendText = if ($profile -eq 'b390') { 'B390/PTL 隔离后端' } else { '标准/BMG 冻结后端' }
    if ($preference -eq 'auto') { $backendText += ' (自动)' }
    $controls['TxtGpuInfo'].Text += " | 后端路由 $backendText"

    $nr = Test-LocalNrReady
    $nrTxt = if ($nr.Full -and $nr.Small) { 'NR Full+Small' } elseif ($nr.Full) { 'NR Full' } else { 'NR 未导入' }
    $optiTxt = if (Test-LocalDepReady 'optiscaler-custom' 64) { '定制OptiScaler就绪' } elseif (Test-LocalDepReady 'optiscaler-official' 64) { '官方OptiScaler就绪' } else { 'OptiScaler未导入' }
    $rsTxt = if (Test-LocalDepReady 'reshade' 64) { 'ReShade64就绪' } else { 'ReShade未导入' }
    $obsTxt = if (Test-LocalDepReady 'portable-obs' 64) { '便携OBS就绪' } else { 'OBS未导入(默认WGC)' }
    $controls['TxtCacheSummary'].Text = "本地缓存: $optiTxt | $nrTxt | $rsTxt | $obsTxt"
}

function Refresh-DepsGrid {
    $sources = Get-Content -Raw -LiteralPath (Join-Path $here 'deps\deps-sources.json') -Encoding UTF8 | ConvertFrom-Json
    $rows = New-Object System.Collections.ObjectModel.ObservableCollection[object]
    $nr = Test-LocalNrReady
    foreach ($d in $sources.dependencies) {
        if ($d.id -eq 'vc-runtime') {
            $rows.Add([pscustomobject]@{
                Id = $d.id; IdDisplay = $d.id; Label = $d.label; Arch = 0; ArchText = '系统'
                StatusText = '系统运行库'; Purpose = $d.purpose; Url = $d.url; SuppUrl = $d.supplementary_url
            })
            continue
        }
        if ($d.id -eq 'nr-weights') {
            $st = if ($nr.Full -and $nr.Small) { '已缓存 (Full+Small)' } elseif ($nr.Full) { '已缓存 (仅 Full)' } else { '未导入（可选）' }
            $rows.Add([pscustomobject]@{
                Id = $d.id; IdDisplay = $d.id; Label = $d.label; Arch = 0; ArchText = '权重'
                StatusText = $st; Purpose = $d.purpose; Url = $d.url; SuppUrl = $d.supplementary_url
            })
            continue
        }
        $arches = if ($d.cache -and $d.cache.Contains('{bits}')) { @(64, 32) } else { @(64) }
        foreach ($arch in $arches) {
            $ok = Test-LocalDepReady $d.id $arch
            $archLabel = if ($d.cache -and $d.cache.Contains('{bits}')) { "${arch}位" } elseif ($d.id -in 'reshade-shaders','vort-motion','feed-shader') { '通用' } else { '64位' }
            $rows.Add([pscustomobject]@{
                Id = $d.id
                IdDisplay = if ($arches.Count -gt 1) { "$($d.id) (x$arch)" } else { $d.id }
                Label = $d.label
                Arch = $arch
                ArchText = $archLabel
                StatusText = if ($ok) { '已缓存就绪' } else { '未导入' }
                Purpose = if ($d.url) { $d.purpose } elseif ($d.source_note) { "$($d.purpose) [$($d.source_note)]" } else { $d.purpose }
                Url = $d.url
                SuppUrl = $d.supplementary_url
            })
        }
    }
    $controls['GridDeps'].ItemsSource = $rows
    Refresh-HeaderGpuAndCache
}

function Apply-GamesFilter {
    $q = $controls['TxtSearch'].Text.Trim()
    $col = New-Object System.Collections.ObjectModel.ObservableCollection[object]
    foreach ($t in @($script:allTargets)) {
        if ($null -eq $t) { continue }
        if (-not $q -or ($t.Name -like "*$q*" -or $t.ExePath -like "*$q*" -or $t.ApiText -like "*$q*" -or $t.RecommendedRoute -like "*$q*")) {
            $col.Add($t)
        }
    }
    $controls['GridGames'].ItemsSource = $col
}

function Run-Scan {
    $window.Cursor = [System.Windows.Input.Cursors]::Wait
    try {
        $oc = Load-OfficialCompatCache $here
        if ($oc) {
            Append-Log "正在只读扫描本机游戏/播放器（官网兼容库缓存: OptiScaler $($oc.OptiCount) 款 / ReShade $($oc.ReShadeCount) 款）..."
        } else {
            Append-Log '正在只读扫描本机游戏/播放器（尚未同步官网兼容库，可点击 [同步官网兼容库] 获取 OptiScaler/ReShade 完整列表）...'
        }
        $script:allTargets = Scan-InstalledTargets -PackageRoot $here -CustomPaths $script:customTargets
        Apply-GamesFilter
        Append-Log "扫描完成，共发现 $($script:allTargets.Count) 个目标程序。"
    } finally {
        $window.Cursor = $null
    }
}

function Invoke-SingleImport([string]$id, [int]$arch, [string]$filePath) {
    $tempRunner = Join-Path $env:TEMP ('nrgui-imp-' + [guid]::NewGuid().ToString('N').Substring(0, 8) + '.ps1')
    try {
        $scriptLines = @(
            '$ErrorActionPreference = "Stop"'
            ('$here = ' + "'" + $here.Replace("'", "''") + "'")
            '$Dll = ""; $ImportsJson = ""; $Skip = @(); $OptiScalerVariant = "custom"; $NonInteractive = $true; $Route = "capture"'
            'function Say([string]$t) { Write-Output $t }'
            'function Get-ExeBits([string]$path) { try { $b = [IO.File]::ReadAllBytes($path); if ($b.Length -lt 64 -or $b[0] -ne 0x4d -or $b[1] -ne 0x5a) { return 0 }; $pe = [BitConverter]::ToInt32($b, 0x3C); if ($pe -lt 0 -or ($pe + 6) -gt $b.Length -or [BitConverter]::ToUInt32($b, $pe) -ne 0x4550) { return 0 }; switch ([BitConverter]::ToUInt16($b, $pe + 4)) { 0x8664 { return 64 } 0x014C { return 32 } } } catch { }; return 0 }'
            '. (Join-Path $here "deps\Import-Dependencies.ps1")'
            ('$entry = Get-Dependency ' + "'" + $id.Replace("'", "''") + "'")
            '$Route = $entry.routes[0]'
            ('$imports["' + $id.Replace('"', '') + '"] = ' + "'" + $filePath.Replace("'", "''") + "'")
            ('if ("' + $id + '" -eq "nr-weights") { $null = Resolve-Models } else { $null = Resolve-Dependency "' + $id + '" ' + $arch + ' }')
        )
        [IO.File]::WriteAllText($tempRunner, ($scriptLines -join "`r`n"), [Text.UTF8Encoding]::new($true))
        $out = & powershell.exe -NoProfile -ExecutionPolicy Bypass -STA -File $tempRunner 2>&1 | Out-String
        foreach ($line in ($out -split "`r?`n")) {
            if ($line.Trim()) { Append-Log $line.Trim() }
        }
    } finally {
        Remove-Item -LiteralPath $tempRunner -Force -ErrorAction SilentlyContinue
    }
    Refresh-DepsGrid
}

function Expand-BundleArchiveTo([string]$archivePath, [string]$destDir) {
    New-Item -ItemType Directory -Force -Path $destDir | Out-Null
    if ($archivePath -like '*.zip') {
        Expand-Archive -LiteralPath $archivePath -DestinationPath $destDir -Force
        return
    }
    $tar = Join-Path $env:SystemRoot 'System32\tar.exe'
    if (-not (Test-Path -LiteralPath $tar -PathType Leaf)) { throw 'System tar.exe unavailable to extract archive.' }
    & $tar -xf $archivePath -C $destDir 2>$null | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "tar.exe exited $LASTEXITCODE extracting $([IO.Path]::GetFileName($archivePath))." }
}

function Invoke-BundleImport([string]$SourcePath, [switch]$Quiet) {
    if (-not (Test-Path -LiteralPath $SourcePath)) { throw "未找到路径: $SourcePath" }
    $bundleWork = Join-Path $env:TEMP ('nrbundle-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
    New-Item -ItemType Directory -Force -Path $bundleWork | Out-Null
    try {
        $scanRoot = $SourcePath
        if (Test-Path -LiteralPath $SourcePath -PathType Leaf) {
            Append-Log "正在解包依赖合集: $([IO.Path]::GetFileName($SourcePath)) ..."
            $scanRoot = Join-Path $bundleWork 'root'
            Expand-BundleArchiveTo $SourcePath $scanRoot
        }
        # Expand one nested level of .zip/.7z/.tar.gz sub-archives if a bundle wraps sub-packages.
        $subArchives = @(Get-ChildItem -LiteralPath $scanRoot -Recurse -File -ErrorAction SilentlyContinue | Where-Object {
            $_.Name -like '*.zip' -or $_.Name -like '*.7z' -or $_.Name -like '*.tar.gz'
        })
        if ($subArchives.Count -gt 0) {
            $subRoot = Join-Path $bundleWork 'sub'
            $scanRootCopy = Join-Path $bundleWork 'merged'
            Copy-Item -LiteralPath $scanRoot -Destination $scanRootCopy -Recurse -Force
            $idx = 0
            foreach ($sa in $subArchives) {
                $idx++
                $subDest = Join-Path $subRoot ("$idx-" + [IO.Path]::GetFileNameWithoutExtension($sa.Name))
                try { Expand-BundleArchiveTo $sa.FullName $subDest } catch { Append-Log "跳过无法解包的子归档 $($sa.Name): $($_.Exception.Message)" }
            }
            if (Test-Path -LiteralPath $subRoot) { Copy-Item -LiteralPath $subRoot -Destination (Join-Path $scanRootCopy '_sub') -Recurse -Force }
            $scanRoot = $scanRootCopy
        }

        $allFiles = @(Get-ChildItem -LiteralPath $scanRoot -Recurse -File -ErrorAction SilentlyContinue)
        $stageDir = Join-Path $bundleWork 'stage'
        New-Item -ItemType Directory -Force -Path $stageDir | Out-Null
        $tasks = New-Object System.Collections.Generic.List[object]

        # 1. NR weights (nvngx_dlssnr.dll): prefer 310.9.16.0 (both) over 310.8.0.0 (full) if multiple present.
        $sourcesCfg = Get-Content -Raw -LiteralPath (Join-Path $here 'deps\deps-sources.json') -Encoding UTF8 | ConvertFrom-Json
        $nrEntry = @($sourcesCfg.dependencies | Where-Object { $_.id -eq 'nr-weights' })[0]
        $nrCands = @($allFiles | Where-Object { $_.Name -ieq 'nvngx_dlssnr.dll' })
        $pickedNr = $null
        foreach ($c in $nrCands) {
            $h = (Get-FileHash -LiteralPath $c.FullName -Algorithm SHA256).Hash
            $m = @($nrEntry.models | Where-Object { $_.sha256 -ieq $h })
            if ($m.Count -eq 1) {
                if (-not $pickedNr -or $m[0].profile -eq 'both') { $pickedNr = $c.FullName }
            }
        }
        if ($pickedNr) { $tasks.Add([pscustomobject]@{ id = 'nr-weights'; arch = 64; file = $pickedNr }) }

        # 2. OptiScaler (prefer custom folder or single OptiScaler.dll for custom; official folder for official).
        $optiCands = @($allFiles | Where-Object { $_.Name -ieq 'OptiScaler.dll' -and (Get-ExeBits $_.FullName) -eq 64 })
        $optiOfficial = @($optiCands | Where-Object { $_.FullName -match 'optiscaler[-_\\/\s]*official' } | Select-Object -First 1)
        $optiCustom = @($optiCands | Where-Object { $_.FullName -notmatch 'optiscaler[-_\\/\s]*official' } | Sort-Object { $_.FullName -match 'custom' } -Descending | Select-Object -First 1)
        if ($optiCustom.Count) { $tasks.Add([pscustomobject]@{ id = 'optiscaler-custom'; arch = 64; file = $optiCustom[0].FullName }) }
        if ($optiOfficial.Count) { $tasks.Add([pscustomobject]@{ id = 'optiscaler-official'; arch = 64; file = $optiOfficial[0].FullName }) }

        # 3. Multi-file & single-file dependencies (with companion sibling check).
        $findWithSiblings = {
            param([string]$anchor, [string[]]$companions, [int]$bitsReq)
            $hits = @($allFiles | Where-Object { $_.Name -ieq $anchor -and (-not $bitsReq -or (Get-ExeBits $_.FullName) -eq $bitsReq) })
            foreach ($hit in $hits) {
                $parent = $hit.DirectoryName
                $ok = $true
                foreach ($comp in $companions) {
                    $cp = Join-Path $parent $comp
                    if (-not (Test-Path -LiteralPath $cp -PathType Leaf)) { $ok = $false; break }
                    if ($bitsReq -and $cp -like '*.dll' -and (Get-ExeBits $cp) -ne $bitsReq) { $ok = $false; break }
                }
                if ($ok) { return $hit.FullName }
            }
            return $null
        }

        $xessFile = & $findWithSiblings 'libxess.dll' @('igxess.dll','XeFX.dll','XeFX_Loader.dll') 64
        if ($xessFile) { $tasks.Add([pscustomobject]@{ id = 'xess'; arch = 64; file = $xessFile }) }

        $xefgFile = & $findWithSiblings 'libxess_fg.dll' @('libxell.dll') 64
        if ($xefgFile) { $tasks.Add([pscustomobject]@{ id = 'xefg'; arch = 64; file = $xefgFile }) }

        $fsrFile = & $findWithSiblings 'amd_fidelityfx_upscaler_dx12.dll' @() 64
        if ($fsrFile) { $tasks.Add([pscustomobject]@{ id = 'fsr4-xmx'; arch = 64; file = $fsrFile }) }

        foreach ($b in @(64, 32)) {
            $rsF = & $findWithSiblings "ReShade$b.dll" @() $b
            if ($rsF) { $tasks.Add([pscustomobject]@{ id = 'reshade'; arch = $b; file = $rsF }) }
            $vkF = & $findWithSiblings 'vulkan-1.dll' @() $b
            if ($vkF) { $tasks.Add([pscustomobject]@{ id = 'vulkan-loader'; arch = $b; file = $vkF }) }
            $dxvkF = & $findWithSiblings 'd3d9.dll' @('dxgi.dll') $b
            if ($dxvkF) { $tasks.Add([pscustomobject]@{ id = 'dxvk'; arch = $b; file = $dxvkF }) }
            $restF = & $findWithSiblings 'ReshadeEffectShaderToggler.addon' @() $b
            if ($restF) { $tasks.Add([pscustomobject]@{ id = 'rest'; arch = $b; file = $restF }) }
            $stF = & $findWithSiblings "ShaderToggler.addon$b" @() $b
            if ($stF) { $tasks.Add([pscustomobject]@{ id = 'shader-toggler'; arch = $b; file = $stF }) }
        }

        $rsShadersF = & $findWithSiblings 'ReShade.fxh' @('ReShadeUI.fxh') 0
        if ($rsShadersF) { $tasks.Add([pscustomobject]@{ id = 'reshade-shaders'; arch = 64; file = $rsShadersF }) }

        $vortF = & $findWithSiblings 'vort_Motion.fx' @('Includes\vort_Defs.fxh','Includes\vort_MotionUtils.fxh') 0
        if ($vortF) { $tasks.Add([pscustomobject]@{ id = 'vort-motion'; arch = 64; file = $vortF }) }

        $feedF = & $findWithSiblings 'DLSS5_Feed.fx' @() 0
        if ($feedF) { $tasks.Add([pscustomobject]@{ id = 'feed-shader'; arch = 64; file = $feedF }) }

        $obsCands = @($allFiles | Where-Object { $_.Name -ieq 'obs64.exe' })
        foreach ($oc in $obsCands) {
            $rt = Split-Path -Parent (Split-Path -Parent $oc.DirectoryName)
            if ((Test-Path -LiteralPath (Join-Path $rt 'obs-plugins\64bit\xess-obs-bridge.dll') -PathType Leaf) -and
                (Test-Path -LiteralPath (Join-Path $rt 'data') -PathType Container)) {
                $obsZip = Join-Path $stageDir 'portable-obs.zip'
                Compress-Archive -LiteralPath $rt -DestinationPath $obsZip -Force
                $tasks.Add([pscustomobject]@{ id = 'portable-obs'; arch = 64; file = $obsZip })
                break
            }
        }

        $playerExe = @($allFiles | Where-Object { $_.Name -ieq 'mpc-hc64.exe' -and (Get-ExeBits $_.FullName) -eq 64 } | Select-Object -First 1)
        if ($playerExe.Count) {
            $tasks.Add([pscustomobject]@{ id = 'video-player'; arch = 64; file = $playerExe[0].FullName })
        }

        $importedCount = 0
        $summary = New-Object System.Collections.Generic.List[string]
        foreach ($t in $tasks) {
            Append-Log "合集匹配 [$($t.id) x$($t.arch)] <- $($t.file)"
            Invoke-SingleImport -id $t.id -arch $t.arch -filePath $t.file
            $ok = if ($t.id -eq 'nr-weights') { (Test-LocalNrReady).Full } else { Test-LocalDepReady $t.id $t.arch }
            if ($ok) {
                $importedCount++
                $summary.Add("$($t.id) (x$($t.arch))")
            }
        }
        Refresh-DepsGrid
        $msg = if ($tasks.Count -eq 0) {
            '未在所选包/目录中识别到可导入的依赖组件（请核对文件名及架构）。'
        } else {
            "合集扫描匹配 $($tasks.Count) 项，当前就绪 $importedCount 项：`n - $($summary -join "`n - ")"
        }
        Append-Log ($msg -replace "`n", ' ')
        if (-not $Quiet) {
            [System.Windows.MessageBox]::Show($msg, '合集一键导入完成') | Out-Null
        }
        return $importedCount
    } finally {
        Remove-Item -LiteralPath $bundleWork -Recurse -Force -ErrorAction SilentlyContinue
    }
}

function Load-CaptureDefaultsToUi {
    $ini = Join-Path $here 'config\capture_defaults.ini'
    if (-not (Test-Path -LiteralPath $ini -PathType Leaf)) { return }
    $raw = Get-Content -LiteralPath $ini -Encoding UTF8
    $vals = @{}
    foreach ($l in $raw) {
        $t = $l.Trim()
        if (-not $t -or $t.StartsWith(';') -or $t.StartsWith('[')) { continue }
        $idx = $t.IndexOf('=')
        if ($idx -gt 0) {
            $vals[$t.Substring(0, $idx).Trim()] = $t.Substring($idx + 1).Trim()
        }
    }
    $sk = if ($vals['SourceKind'] -ieq 'video') { 'video' } else { 'window' }
    $controls['CmbCapSourceKind'].SelectedIndex = if ($sk -eq 'video') { 1 } else { 0 }
    $ih = $vals['InputHeight']
    $controls['CmbCapInputHeight'].SelectedIndex = if ($ih -eq '720' -and $sk -eq 'video') { 1 } elseif ($ih -eq '1080' -and $sk -eq 'video') { 2 } else { 0 }
    $controls['CmbCapInputHeight'].IsEnabled = ($sk -eq 'video')
    $controls['ChkFollowSource'].IsChecked = ($vals['FollowSource'] -ne '0')
    $controls['TxtFrameRate'].Text = if ($vals['FrameRate']) { $vals['FrameRate'] } else { '60' }
    $controls['CmbPacing'].SelectedIndex = if ($vals['Pacing'] -eq '1') { 1 } else { 0 }
    $dup = [int]($vals['DuplicateDetection'] -as [int])
    $controls['CmbDuplicate'].SelectedIndex = if ($dup -eq 1) { 1 } elseif ($dup -eq 2) { 2 } else { 0 }
    $controls['ChkIdleRedraw'].IsChecked = ($vals['IdleRedraw'] -ne '0')
    $controls['TxtIdleRate'].Text = if ($vals['IdleRate']) { $vals['IdleRate'] } else { '30' }
    $controls['ChkXellPacing'].IsChecked = ($vals['XeLLOwnsPacing'] -eq '1')
    $controls['ChkRtssSync'].IsChecked = ($vals['RTSSSync'] -eq '1')
}

# Event Wiring
function Invoke-EnhancedVideoPlayer([switch]$SetupOnly) {
    if (-not (Test-LocalDepReady 'video-player' 64)) {
        if ($SetupOnly) { throw 'video-player is not cached.' }
        $ans = [System.Windows.MessageBox]::Show(
            "尚未导入便携视频播放器 (video-player / mpc-hc64.exe)。`n`n点击【是】前往依赖中心导入播放器或依赖合集包。",
            '未导入视频播放器',
            [System.Windows.MessageBoxButton]::YesNo,
            [System.Windows.MessageBoxImage]::Information
        )
        if ($ans -eq [System.Windows.MessageBoxResult]::Yes) { $controls['MainTabs'].SelectedIndex = 1 }
        return
    }
    $playerCache = Join-Path $here 'deps\video-player'
    $playerRuntime = Join-Path $here 'player-runtime'
    $playerExe = Join-Path $playerRuntime 'mpc-hc64.exe'
    $manifest = Join-Path $playerRuntime 'intel-nr-universal-install.txt'
    if (-not (Test-Path -LiteralPath $playerExe -PathType Leaf)) {
        New-Item -ItemType Directory -Force -Path $playerRuntime | Out-Null
        foreach ($item in Get-ChildItem -LiteralPath $playerCache -Force) {
            if ($item.Name -eq 'IMPORT.json') { continue }
            Copy-Item -LiteralPath $item.FullName -Destination $playerRuntime -Recurse -Force
        }
        Append-Log "已准备便携播放器运行目录: $playerRuntime"
    }
    if (-not (Test-Path -LiteralPath $manifest -PathType Leaf)) {
        $variant = if ($controls['CmbVariant'].SelectedItem) { [string]$controls['CmbVariant'].SelectedItem.Tag } else { 'custom' }
        $nrBackend = if ($controls['CmbNrBackend'].SelectedItem) { [string]$controls['CmbNrBackend'].SelectedItem.Tag } else { 'auto' }
        Append-Log "正在为内置 MPC-HC 自动部署 ReShade + OptiHost 增强路线 ($variant / $nrBackend)..."
        $out = & powershell.exe -NoProfile -ExecutionPolicy Bypass -STA -File (Join-Path $here 'Install-IntelNR.ps1') -Target $playerExe -Route reshade -OptiScalerVariant $variant -NrBackend $nrBackend -NonInteractive 2>&1 | Out-String
        foreach ($l in ($out -split "`r?`n")) { if ($l.Trim()) { Append-Log $l.Trim() } }
        if ($LASTEXITCODE -ne 0) { throw "MPC-HC 增强部署失败，退出码 $LASTEXITCODE" }
    } elseif (-not (Get-Process -Name 'OptiHost' -ErrorAction SilentlyContinue)) {
        $srcHost = Join-Path $here 'host\OptiHost.exe'
        $dstHost = Join-Path $playerRuntime 'Intel-NR-Suite\OptiHost.exe'
        if ((Test-Path -LiteralPath $srcHost -PathType Leaf) -and (Test-Path -LiteralPath $dstHost -PathType Leaf)) {
            $h1 = (Get-FileHash -LiteralPath $srcHost -Algorithm SHA256).Hash
            $h2 = (Get-FileHash -LiteralPath $dstHost -Algorithm SHA256).Hash
            if ($h1 -ne $h2) {
                Copy-Item -LiteralPath $srcHost -Destination $dstHost -Force
                Append-Log '已自动更新内置播放器中的 OptiHost.exe。'
            }
        }
    }
    if (-not $SetupOnly) {
        Append-Log "已拉起增强视频播放器: $playerExe (播放视频后按 Insert 开 OptiScaler，Home 开 ReShade)"
        Start-Process $playerExe -WorkingDirectory $playerRuntime
    }
}

$controls['BtnLaunchVideoPlayer'].Add_Click({
    $window.Cursor = [System.Windows.Input.Cursors]::Wait
    try {
        Invoke-EnhancedVideoPlayer
    } catch {
        Append-Log "拉起视频播放器失败: $($_.Exception.Message)"
        if (-not $SelfTestPlayerSetup) {
            [System.Windows.MessageBox]::Show("拉起视频播放器失败：`n$($_.Exception.Message)", '错误', [System.Windows.MessageBoxButton]::OK, [System.Windows.MessageBoxImage]::Error) | Out-Null
        }
    } finally {
        $window.Cursor = $null
    }
})

$compatDocs = (Load-CompatRules $here).docs
$controls['BtnOptiWiki'].Add_Click({
    if ($compatDocs.optiscaler_compat) { Start-Process $compatDocs.optiscaler_compat }
})
$controls['BtnReShadeDocs'].Add_Click({
    if ($compatDocs.reshade_compat) { Start-Process $compatDocs.reshade_compat }
})
$controls['BtnOpenPkg'].Add_Click({ Start-Process explorer.exe $here })

$controls['BtnScan'].Add_Click({ Run-Scan })
$controls['BtnSyncCompat'].Add_Click({
    $window.Cursor = [System.Windows.Input.Cursors]::Wait
    try {
        Append-Log '正在在线同步 OptiScaler 官方 Wiki 与 ReShade (PCGamingWiki) 兼容数据库...'
        $res = Sync-OfficialCompatDocs -PackageRoot $here
        foreach ($w in $res.Warnings) { Append-Log "警告: $w" }
        Append-Log "官网兼容库同步完成: OptiScaler $($res.OptiCount) 款 / ReShade $($res.ReShadeCount) 款 (UTC $($res.UpdatedUtc))"
        Run-Scan
    } catch {
        Append-Log "同步官网兼容库失败: $($_.Exception.Message)"
        [System.Windows.MessageBox]::Show("同步官网兼容库失败：`n$($_.Exception.Message)", '同步失败', [System.Windows.MessageBoxButton]::OK, [System.Windows.MessageBoxImage]::Warning) | Out-Null
    } finally {
        $window.Cursor = $null
    }
})
$controls['TxtSearch'].Add_TextChanged({ Apply-GamesFilter })

$controls['BtnAddExe'].Add_Click({
    $d = New-Object System.Windows.Forms.OpenFileDialog
    $d.Title = '选择游戏或播放器主程序 EXE'
    $d.Filter = 'Executable (*.exe)|*.exe'
    if ($d.ShowDialog() -eq [System.Windows.Forms.DialogResult]::OK) {
        $p = (Resolve-Path -LiteralPath $d.FileName).Path
        if ($script:customTargets -notcontains $p) {
            $script:customTargets += $p
            $script:customTargets | ConvertTo-Json | Set-Content -LiteralPath $customTargetsFile -Encoding UTF8
        }
        Run-Scan
    }
})

$controls['BtnAddDir'].Add_Click({
    $d = New-Object System.Windows.Forms.FolderBrowserDialog
    $d.Description = '选择游戏或播放器所在文件夹'
    if ($d.ShowDialog() -eq [System.Windows.Forms.DialogResult]::OK) {
        $p = (Resolve-Path -LiteralPath $d.SelectedPath).Path
        if ($script:customTargets -notcontains $p) {
            $script:customTargets += $p
            $script:customTargets | ConvertTo-Json | Set-Content -LiteralPath $customTargetsFile -Encoding UTF8
        }
        Run-Scan
    }
})

$controls['CmbRoute'].Add_SelectionChanged({
    $sel = $controls['CmbRoute'].SelectedItem
    $controls['CmbProxyDll'].IsEnabled = ($sel -and [string]$sel.Tag -eq 'optiscaler')
})

$controls['GridGames'].Add_SelectionChanged({
    $row = $controls['GridGames'].SelectedItem
    if (-not $row) {
        $controls['BannerAntiCheat'].Visibility = 'Collapsed'
        return
    }
    $proxyHint = if ($row.RecommendedProxy) { "  |  推荐代理: $($row.RecommendedProxy) ($($row.ProxyReason))" } else { '' }
    $controls['TxtSelectedTarget'].Text = "$($row.Name)  |  $($row.ExePath)  |  当前: $($row.InstallState)$proxyHint"
    if ($row.HasAntiCheat) {
        $controls['TxtAntiCheatWarn'].Text = "警告：检测到反作弊 ($($row.AntiCheatText))！强烈推荐 [capture] 板块 3 外部捕获（零注入防封）。若手动改选注入路线可无视风险强装，但可能被反作弊拦截或封号。"
        $controls['BannerAntiCheat'].Visibility = 'Visible'
    } else {
        $controls['BannerAntiCheat'].Visibility = 'Collapsed'
    }
    foreach ($item in $controls['CmbRoute'].Items) {
        if ($item.Tag -eq $row.RecommendedRoute) {
            $controls['CmbRoute'].SelectedItem = $item
            break
        }
    }
    $controls['CmbProxyDll'].SelectedIndex = 0
    $controls['CmbProxyDll'].IsEnabled = ([string]$controls['CmbRoute'].SelectedItem.Tag -eq 'optiscaler')
})

$controls['BtnInstall'].Add_Click({
    $row = $controls['GridGames'].SelectedItem
    if (-not $row) {
        [System.Windows.MessageBox]::Show('请先在列表中选择一个目标程序。', '提示') | Out-Null
        return
    }
    $route = [string]$controls['CmbRoute'].SelectedItem.Tag
    $variant = [string]$controls['CmbVariant'].SelectedItem.Tag
    $bits = if ($row.Bits -eq 32) { 32 } else { 64 }

    if ($row.HasAntiCheat -and $route -ne 'capture') {
        $warnAns = [System.Windows.MessageBox]::Show(
            "高风险操作警告！`n`n目标 [$($row.Name)] 检测到反作弊：$($row.AntiCheatText)`n`n强烈推荐使用 [capture]（板块 3 便携OBS/WGC 外部捕获，零注入防封）。`n你当前选择的是注入路线 [$route]，可能导致无法进游戏或封号！`n`n确定要无视风险直接强行安装吗？",
            '反作弊高风险确认',
            [System.Windows.MessageBoxButton]::YesNo,
            [System.Windows.MessageBoxImage]::Warning
        )
        if ($warnAns -ne [System.Windows.MessageBoxResult]::Yes) {
            Append-Log "已取消对反作弊目标 [$($row.Name)] 的 [$route] 强装操作。"
            return
        }
        Append-Log "用户确认无视反作弊 ($($row.AntiCheatText)) 风险，继续向 [$($row.Name)] 安装 [$route]..."
    }

    $missingCore = New-Object System.Collections.Generic.List[string]
    if (-not (Test-LocalDepReady "optiscaler-$variant" 64)) { $missingCore.Add("optiscaler-$variant") }
    if ($route -in 'reshade', 'vulkan', 'dx9' -and -not (Test-LocalDepReady 'reshade' $bits)) { $missingCore.Add("reshade (x$bits)") }
    if ($route -in 'vulkan', 'dx9' -and -not (Test-LocalDepReady 'vulkan-loader' $bits)) { $missingCore.Add("vulkan-loader (x$bits)") }
    if ($route -eq 'dx9' -and -not (Test-LocalDepReady 'dxvk' $bits)) { $missingCore.Add("dxvk (x$bits)") }

    if ($missingCore.Count -gt 0) {
        $missingText = $missingCore -join "`n - "
        $ans = [System.Windows.MessageBox]::Show(
            "当前路线 [$route] 所需的以下组件尚未导入包内缓存：`n - $missingText`n`n点击【是】先前往 [依赖中心] 导入组件；`n点击【否】仍继续仅部署我方骨架（未导入功能将自动跳过）。",
            '缺少依赖提示',
            [System.Windows.MessageBoxButton]::YesNoCancel,
            [System.Windows.MessageBoxImage]::Question
        )
        if ($ans -eq [System.Windows.MessageBoxResult]::Yes) {
            $controls['MainTabs'].SelectedIndex = 1
            return
        }
        if ($ans -eq [System.Windows.MessageBoxResult]::Cancel) { return }
    }

    $window.Cursor = [System.Windows.Input.Cursors]::Wait
    try {
        $nrBackend = if ($controls['CmbNrBackend'].SelectedItem) { [string]$controls['CmbNrBackend'].SelectedItem.Tag } else { 'auto' }
        $proxyDll = if ($controls['CmbProxyDll'].SelectedItem) { [string]$controls['CmbProxyDll'].SelectedItem.Tag } else { 'auto' }
        Append-Log "开始安装 [$route / $variant / $nrBackend / proxy=$proxyDll] 到 $($row.ExePath)..."
        $instArgs = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-STA', '-File', (Join-Path $here 'Install-IntelNR.ps1'), '-Target', $row.ExePath, '-Route', $route, '-OptiScalerVariant', $variant, '-NrBackend', $nrBackend, '-ProxyDll', $proxyDll, '-NonInteractive')
        if ($controls['ChkEnableUiMask'].IsChecked) { $instArgs += '-EnableUiMask' }
        $out = & powershell.exe @instArgs 2>&1 | Out-String
        $code = $LASTEXITCODE
        foreach ($l in ($out -split "`r?`n")) { if ($l.Trim()) { Append-Log $l.Trim() } }
        Append-Log "安装流程结束，退出码: $code"
        Run-Scan
    } finally {
        $window.Cursor = $null
    }
})

$controls['BtnUninstall'].Add_Click({
    $row = $controls['GridGames'].SelectedItem
    if (-not $row) { return }
    $window.Cursor = [System.Windows.Input.Cursors]::Wait
    try {
        Append-Log "正在卸载还原 $($row.GameDir)..."
        $out = & powershell.exe -NoProfile -ExecutionPolicy Bypass -STA -File (Join-Path $here 'Install-IntelNR.ps1') -Target $row.ExePath -Route remove -NonInteractive 2>&1 | Out-String
        foreach ($l in ($out -split "`r?`n")) { if ($l.Trim()) { Append-Log $l.Trim() } }
        Run-Scan
    } finally {
        $window.Cursor = $null
    }
})

$controls['BtnCleanLegacy'].Add_Click({
    $row = $controls['GridGames'].SelectedItem
    if (-not $row) {
        [System.Windows.MessageBox]::Show('请先在列表中选择一个目标程序。', '提示') | Out-Null
        return
    }
    $ans = [System.Windows.MessageBox]::Show(
        "将把 [$($row.Name)] 目录中残留的旧版 OptiScaler / ReShade / v0.8 Mod 文件安全移入时间戳备份目录，不会删除游戏本体文件。`n请先确认游戏已正常退出。确定继续吗？",
        '清理外部/旧版 Mod 残留',
        [System.Windows.MessageBoxButton]::YesNo,
        [System.Windows.MessageBoxImage]::Question
    )
    if ($ans -ne [System.Windows.MessageBoxResult]::Yes) { return }
    $window.Cursor = [System.Windows.Input.Cursors]::Wait
    try {
        Append-Log "正在清理 $($row.GameDir) 中的外部/旧版 Mod 残留..."
        $out = & powershell.exe -NoProfile -ExecutionPolicy Bypass -STA -File (Join-Path $here 'Install-IntelNR.ps1') -Target $row.ExePath -Route clean-legacy -NonInteractive 2>&1 | Out-String
        $code = $LASTEXITCODE
        foreach ($l in ($out -split "`r?`n")) { if ($l.Trim()) { Append-Log $l.Trim() } }
        Append-Log "清理流程结束，退出码: $code"
        Run-Scan
    } finally {
        $window.Cursor = $null
    }
})

$controls['BtnLaunchTarget'].Add_Click({
    $row = $controls['GridGames'].SelectedItem
    if (-not $row) { return }
    $rsCmd = Join-Path $row.GameDir 'Start-With-ReShade.cmd'
    $capCmd = Join-Path $row.GameDir 'Start-OptiHost.cmd'
    if (Test-Path -LiteralPath $rsCmd -PathType Leaf) {
        Start-Process $rsCmd -WorkingDirectory $row.GameDir
    } elseif (Test-Path -LiteralPath $capCmd -PathType Leaf) {
        Start-Process $capCmd -WorkingDirectory $row.GameDir
    } else {
        Start-Process $row.ExePath -WorkingDirectory $row.GameDir
    }
})

$controls['BtnOpenDir'].Add_Click({
    $row = $controls['GridGames'].SelectedItem
    if ($row -and (Test-Path -LiteralPath $row.GameDir -PathType Container)) {
        Start-Process explorer.exe $row.GameDir
    }
})

$controls['BtnCollectLogs'].Add_Click({
    $row = $controls['GridGames'].SelectedItem
    if (-not $row) { return }
    $out = & powershell.exe -NoProfile -ExecutionPolicy Bypass -STA -File (Join-Path $here 'Install-IntelNR.ps1') -Target $row.ExePath -Route logs -NonInteractive 2>&1 | Out-String
    foreach ($l in ($out -split "`r?`n")) { if ($l.Trim()) { Append-Log $l.Trim() } }
})

$controls['BtnRefreshDeps'].Add_Click({ Refresh-DepsGrid; Append-Log '已刷新依赖缓存状态。' })

$controls['BtnImportBundleArchive'].Add_Click({
    $d = New-Object System.Windows.Forms.OpenFileDialog
    $d.Title = '选择依赖合集压缩包（.zip / .7z / .tar.gz）'
    $d.Filter = '合集归档 (*.zip;*.7z;*.tar.gz)|*.zip;*.7z;*.tar.gz|All Files (*.*)|*.*'
    if ($d.ShowDialog() -ne [System.Windows.Forms.DialogResult]::OK) { return }
    $window.Cursor = [System.Windows.Input.Cursors]::Wait
    try {
        $null = Invoke-BundleImport -SourcePath $d.FileName
    } catch {
        Append-Log "合集导入失败: $($_.Exception.Message)"
        [System.Windows.MessageBox]::Show("合集导入失败：`n$($_.Exception.Message)", '错误', [System.Windows.MessageBoxButton]::OK, [System.Windows.MessageBoxImage]::Error) | Out-Null
    } finally {
        $window.Cursor = $null
    }
})

$controls['BtnImportBundleFolder'].Add_Click({
    $d = New-Object System.Windows.Forms.FolderBrowserDialog
    $d.Description = '选择包含第三方依赖文件/子目录的文件夹（将递归扫描并一键校验缓存）'
    if ($d.ShowDialog() -ne [System.Windows.Forms.DialogResult]::OK) { return }
    $window.Cursor = [System.Windows.Input.Cursors]::Wait
    try {
        $null = Invoke-BundleImport -SourcePath $d.SelectedPath
    } catch {
        Append-Log "目录批量导入失败: $($_.Exception.Message)"
        [System.Windows.MessageBox]::Show("目录批量导入失败：`n$($_.Exception.Message)", '错误', [System.Windows.MessageBoxButton]::OK, [System.Windows.MessageBoxImage]::Error) | Out-Null
    } finally {
        $window.Cursor = $null
    }
})

$controls['BtnOpenDepUrl'].Add_Click({
    $dep = $controls['GridDeps'].SelectedItem
    if (-not $dep) { return }
    $u = if ($dep.Url) { $dep.Url } elseif ($dep.SuppUrl) { $dep.SuppUrl } else { $null }
    if ($u) {
        Start-Process $u
    } else {
        [System.Windows.MessageBox]::Show("该组件 ($($dep.Id)) 为本地保留入口或第三方自主获取项，请查看 [适用路线与说明] 列中的要求后直接点击【导入本地文件】。", '无固定下载链接') | Out-Null
    }
})

$controls['BtnImportDep'].Add_Click({
    $dep = $controls['GridDeps'].SelectedItem
    if (-not $dep) {
        [System.Windows.MessageBox]::Show('请先在表格中选中一行需要导入的组件。', '提示') | Out-Null
        return
    }
    if ($dep.Id -eq 'vc-runtime') {
        if ($dep.Url) { Start-Process $dep.Url }
        return
    }
    $d = New-Object System.Windows.Forms.OpenFileDialog
    $d.Title = "导入 $($dep.Label)"
    $patterns = '*.dll;*.zip;*.7z;*.tar.gz;*.fx;*.fxh;*.addon;*.addon64;*.addon32'
    $d.Filter = "支持的文件 ($patterns)|$patterns|All Files (*.*)|*.*"
    if ($d.ShowDialog() -ne [System.Windows.Forms.DialogResult]::OK) { return }
    $window.Cursor = [System.Windows.Input.Cursors]::Wait
    try {
        Invoke-SingleImport -id $dep.Id -arch ([int]$dep.Arch) -filePath $d.FileName
    } finally {
        $window.Cursor = $null
    }
})

$controls['CmbNrBackend'].Add_SelectionChanged({ Refresh-HeaderGpuAndCache })
$controls['CmbCapSourceKind'].Add_SelectionChanged({
    $sk = [string]$controls['CmbCapSourceKind'].SelectedItem.Tag
    $controls['CmbCapInputHeight'].IsEnabled = ($sk -eq 'video')
    if ($sk -ne 'video') { $controls['CmbCapInputHeight'].SelectedIndex = 0 }
})

$controls['BtnSaveCapture'].Add_Click({
    $sk = [string]$controls['CmbCapSourceKind'].SelectedItem.Tag
    $ih = if ($sk -eq 'video') { [string]$controls['CmbCapInputHeight'].SelectedItem.Tag } else { '0' }
    $follow = if ($controls['ChkFollowSource'].IsChecked) { 1 } else { 0 }
    $fps = [Math]::Max(15, [Math]::Min(360, ([int]($controls['TxtFrameRate'].Text -as [int]))))
    if ($fps -lt 15) { $fps = 60 }
    $pacing = [string]$controls['CmbPacing'].SelectedItem.Tag
    $dup = [string]$controls['CmbDuplicate'].SelectedItem.Tag
    $idle = if ($controls['ChkIdleRedraw'].IsChecked) { 1 } else { 0 }
    $idleRate = [Math]::Max(15, [Math]::Min(360, ([int]($controls['TxtIdleRate'].Text -as [int]))))
    if ($idleRate -lt 15) { $idleRate = 30 }
    $xell = if ($controls['ChkXellPacing'].IsChecked) { 1 } else { 0 }
    $rtss = if ($controls['ChkRtssSync'].IsChecked) { 1 } else { 0 }

    $lines = @(
        '; Applied at the next host start. Games retain their own render/client size.'
        '[OBS]'
        "SourceKind=$sk"
        "InputHeight=$ih"
        ''
        '[CaptureTiming]'
        "FollowSource=$follow"
        "FrameRate=$fps"
        "Pacing=$pacing"
        "DuplicateDetection=$dup"
        "IdleRedraw=$idle"
        "IdleRate=$idleRate"
        "XeLLOwnsPacing=$xell"
        "RTSSSync=$rtss"
    )
    [IO.File]::WriteAllText((Join-Path $here 'config\capture_defaults.ini'), ($lines -join "`r`n") + "`r`n", [Text.UTF8Encoding]::new($false))
    Append-Log "已保存 config\capture_defaults.ini (SourceKind=$sk, InputHeight=$ih, FollowSource=$follow, FrameRate=$fps, Pacing=$pacing, Duplicate=$dup)。"
})

$controls['BtnOpenCaptureLauncher'].Add_Click({
    $row = $controls['GridGames'].SelectedItem
    $targetLauncher = if ($row -and (Test-Path -LiteralPath (Join-Path $row.GameDir 'Intel-NR-Suite\OptiHostLauncher.exe') -PathType Leaf)) {
        Join-Path $row.GameDir 'Intel-NR-Suite\OptiHostLauncher.exe'
    } else {
        Join-Path $here 'host\OptiHostLauncher.exe'
    }
    if (Test-Path -LiteralPath $targetLauncher -PathType Leaf) {
        Start-Process $targetLauncher -WorkingDirectory (Split-Path -Parent $targetLauncher)
    } else {
        [System.Windows.MessageBox]::Show("未找到 OptiHostLauncher.exe：$targetLauncher", '提示') | Out-Null
    }
})

Refresh-DepsGrid
Load-CaptureDefaultsToUi
Run-Scan
if ($SelfTestBundle) {
    $null = Invoke-BundleImport -SourcePath $SelfTestBundle -Quiet
    exit 0
}
if ($SelfTestPlayerSetup) {
    Invoke-EnhancedVideoPlayer -SetupOnly
    exit 0
}
if ($SelfTestXaml) {
    exit 0
}
$null = $window.ShowDialog()
} catch {
    if ($SelfTestXaml -or $SelfTestBundle -or $SelfTestPlayerSetup) {
        [Console]::Error.WriteLine("STARTUP_ERROR: $($_.Exception.Message)`n$($_.InvocationInfo.PositionMessage)")
        exit 1
    }
    [System.Windows.MessageBox]::Show(
        "Intel NR Manager 启动失败：`n$($_.Exception.Message)`n$($_.InvocationInfo.PositionMessage)",
        'Intel NR Manager 错误',
        [System.Windows.MessageBoxButton]::OK,
        [System.Windows.MessageBoxImage]::Error
    ) | Out-Null
    exit 1
}
