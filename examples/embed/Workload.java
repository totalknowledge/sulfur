import java.nio.file.Files;
import java.nio.file.Path;
import java.util.function.Function;

public final class Workload {
    private static long calls;

    public static long nextCall() {
        return ++calls;
    }

    public static Function<Object[], Object> callback() {
        return args -> ((Long)args[0]) + 3;
    }

    public static long add(long first, long second) {
        return first + second;
    }

    public static long throughHost(long number) throws ReflectiveOperationException {
        var bridge = Class.forName("SulfurJavaBridge");
        var call = bridge.getMethod("call", String.class, Object[].class);
        return (Long)call.invoke(null, "test.double", new Object[] {number});
    }

    public static Object typedBinding() throws ReflectiveOperationException {
        var bridge = Class.forName("SulfurJavaBridge");
        var call = bridge.getMethod("call", String.class, Object[].class);
        return call.invoke(null, "engine.tools.convert", new Object[] {
            true, -4294967297L, 1.25, "café", new byte[] {0, (byte)255, 7}, callback()
        });
    }

    public static Object echo(Object input) {
        return input;
    }

    public static Object roundTrip(Object input) throws ReflectiveOperationException {
        var bridge = Class.forName("SulfurJavaBridge");
        var call = bridge.getMethod("call", String.class, Object[].class);
        return call.invoke(null, "engine.tools.portable", new Object[] {input});
    }

    public static Function<Object[], Object> makeStructuredCallback() {
        return args -> {
            try {
                return roundTrip(args[0]);
            } catch (ReflectiveOperationException exception) {
                throw new IllegalStateException(exception);
            }
        };
    }

    public static Object structuredCallback(Object input) {
        return callWithCallback(makeStructuredCallback(), input);
    }

    public static Object callWithCallback(Function<Object[], Object> callback, Object input) {
        return callback.apply(new Object[] {input});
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
