using System;
using System.IO;
using System.Reflection;
using System.Windows;

namespace OptScalerNR.Launcher
{
    public static class Program
    {
        public static DateTime StartedUtc { get; private set; }

        [STAThread]
        public static int Main(string[] args)
        {
            StartedUtc = DateTime.UtcNow;
            try
            {
                var app = new Application();
                app.ShutdownMode = ShutdownMode.OnMainWindowClose;
                var window = MainController.Create(args);
                app.MainWindow = window;
                window.Show();
                return app.Run();
            }
            catch (Exception ex)
            {
                try
                {
                    var dir = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "IntelNR", "Launcher");
                    Directory.CreateDirectory(dir);
                    File.WriteAllText(Path.Combine(dir, "crash.log"), DateTime.Now.ToString("o") + Environment.NewLine + ex.ToString());
                }
                catch { }
                MessageBox.Show("Intel NR Launcher 启动失败：\n" + ex.Message, "Intel NR Launcher", MessageBoxButton.OK, MessageBoxImage.Error);
                return 1;
            }
        }

        public static Stream OpenXaml(string name)
        {
            var asm = Assembly.GetExecutingAssembly();
            var stream = asm.GetManifestResourceStream("OptScalerNR.Launcher." + name);
            if (stream == null)
                throw new FileNotFoundException("Missing embedded XAML " + name);
            return stream;
        }
    }
}
