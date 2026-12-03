import java.nio.file.Files;
import java.nio.file.Path;

public final class Workload {
    private static long calls;

    public static long nextCall() {
        return ++calls;
    }

    public static long add(long first, long second) {
        return first + second;
    }

    public static long throughHost(long number) throws ReflectiveOperationException {
        var bridge = Class.forName("SulfurJavaBridge");
        var call = bridge.getMethod("call", String.class, Object[].class);
        return (Long)call.invoke(null, "test.double", new Object[] {number});
    }

    public static Object[] values(String text, long[] numbers) {
        return new Object[] {text, numbers, true};
    }

    public static boolean fileDenied() {
        try {
            return Files.readAllBytes(Path.of("/etc/passwd")).length == 0;
        } catch (Exception | LinkageError exception) {
            return true;
        }
    }

    public static void fail() {
        throw new IllegalArgumentException("workload exception");
    }

    public static void spin() {
        while (true) {
            Thread.onSpinWait();
        }
    }
}
