import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.lang.reflect.Array;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.lang.reflect.Modifier;
import java.math.BigInteger;
import java.nio.charset.StandardCharsets;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.CharBuffer;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.function.Function;
import java.util.zip.ZipInputStream;

public final class SulfurJavaBridge extends ClassLoader {
    private static final int MAX_CLASSES = 1024;
    private static final int MAX_CLASS_BYTES = 8 * 1024 * 1024;
    private final HashMap<String, byte[]> classes = new HashMap<>();
    private Class<?> entry;

    public SulfurJavaBridge() {
        super(ClassLoader.getPlatformClassLoader());
    }

    public static native Object call(String name, Object[] args);

    public static final class TypedBuffer {
        private final byte[] encoded;

        public TypedBuffer(byte[] encoded) {
            if (encoded.length < 8 || encoded[0] != 9 || Byte.toUnsignedInt(encoded[1]) > 9 ||
                    (encoded[2] != 1 && encoded[2] != 2) || Byte.toUnsignedInt(encoded[3]) > 32 ||
                    encoded.length < 8 + 8 * Byte.toUnsignedInt(encoded[3])) {
                throw new IllegalArgumentException("Invalid portable typed buffer");
            }
            this.encoded = encoded.clone();
        }

        public int element() {
            return Byte.toUnsignedInt(encoded[1]);
        }

        public long[] shape() {
            ByteBuffer metadata = ByteBuffer.wrap(encoded).order(ByteOrder.LITTLE_ENDIAN);
            long[] dimensions = new long[Byte.toUnsignedInt(metadata.get(3))];
            metadata.position(4);
            for (int i = 0; i < dimensions.length; ++i) {
                dimensions[i] = metadata.getLong();
            }
            return dimensions;
        }

        public ByteBuffer data() {
            int offset = 4 + 8 * Byte.toUnsignedInt(encoded[3]) + 4;
            return ByteBuffer.wrap(encoded, offset, encoded.length - offset).slice().asReadOnlyBuffer()
                .order(encoded[2] == 1 ? ByteOrder.LITTLE_ENDIAN : ByteOrder.BIG_ENDIAN);
        }

        public byte[] encoded() {
            return encoded.clone();
        }
    }

    public static String decode(byte[] bytes) throws Exception {
        return StandardCharsets.UTF_8.newDecoder().decode(ByteBuffer.wrap(bytes)).toString();
    }

    public static byte[] encode(String text) throws Exception {
        ByteBuffer encoded = StandardCharsets.UTF_8.newEncoder().encode(CharBuffer.wrap(text));
        byte[] bytes = new byte[encoded.remaining()];
        encoded.get(bytes);
        return bytes;
    }

    public static BigInteger unsignedLong(long bits) {
        return BigInteger.valueOf(bits & Long.MAX_VALUE).setBit(63);
    }

    public static Object[] unpack(Object array, int limit) {
        int length = Array.getLength(array);
        if (length > limit) {
            throw new IndexOutOfBoundsException("Java array exceeds the value budget");
        }
        Object[] items = new Object[length];
        for (int i = 0; i < length; ++i) {
            items[i] = Array.get(array, i);
        }
        return items;
    }

    public static Map<String, Object> createMap() {
        return new LinkedHashMap<>();
    }

    public static Object[] mapEntries(Map<?, ?> map, int limit) {
        if (map.size() > limit) {
            throw new IndexOutOfBoundsException("Java map exceeds the value budget");
        }
        Object[] items = new Object[2 * map.size()];
        int index = 0;
        for (Map.Entry<?, ?> entry : map.entrySet()) {
            if (!(entry.getKey() instanceof String key)) {
                throw new IllegalArgumentException("Java map keys must be strings");
            }
            items[index++] = key;
            items[index++] = entry.getValue();
        }
        return items;
    }

    public static Object normalize(Object value, int limit) {
        if (value == null || value instanceof Boolean || value instanceof Long || value instanceof Double ||
                value instanceof String || value instanceof byte[] || value instanceof Object[] ||
                value instanceof Function<?, ?> || value instanceof Map<?, ?> || value instanceof TypedBuffer) {
            return value;
        }
        if (value instanceof Byte || value instanceof Short || value instanceof Integer) {
            return ((Number)value).longValue();
        }
        if (value instanceof BigInteger integer) {
            if (integer.bitLength() <= 63) {
                return integer.longValue();
            }
            if (integer.signum() > 0 && integer.bitLength() == 64) {
                return integer;
            }
            throw new IllegalArgumentException("Java integer exceeds transfer range");
        }
        if (value instanceof Float number) {
            return number.doubleValue();
        }
        if (value instanceof Character character) {
            return (long)character;
        }
        if (value.getClass().isArray()) {
            return unpack(value, limit);
        }
        throw new IllegalArgumentException("Unsupported Java result type");
    }

    public static void warm() throws Exception {
        decode(encode("Sulfur"));
        normalize(unsignedLong(-1), 1);
        unpack(new long[] {1}, 1);
        Map<String, Object> map = createMap();
        map.put("Sulfur", 1);
        mapEntries(map, 1);
        new TypedBuffer(new byte[] {9, 1, 1, 0, 1, 0, 0, 0, 0}).data();
        try (ZipInputStream archive = new ZipInputStream(new ByteArrayInputStream(new byte[0]))) {
            archive.getNextEntry();
        }
        SulfurJavaBridge bridge = new SulfurJavaBridge();
        bridge.getClass().getDeclaredMethods();
    }

    public void load(byte[] artifact) throws Exception {
        if (artifact.length < 4) {
            throw new IllegalArgumentException("Incomplete Java artifact");
        }
        if ((artifact[0] & 255) == 0xca && (artifact[1] & 255) == 0xfe &&
                (artifact[2] & 255) == 0xba && (artifact[3] & 255) == 0xbe) {
            entry = defineClass(null, artifact, 0, artifact.length);
            return;
        }
        if (artifact[0] != 'P' || artifact[1] != 'K' || artifact[2] != 3 || artifact[3] != 4) {
            throw new IllegalArgumentException("Expected a Java class or JAR");
        }
        try (ZipInputStream archive = new ZipInputStream(new ByteArrayInputStream(artifact))) {
            byte[] buffer = new byte[8192];
            int remaining = MAX_CLASS_BYTES;
            int entries = 0;
            for (var file = archive.getNextEntry(); file != null; file = archive.getNextEntry()) {
                if (++entries > MAX_CLASSES) {
                    throw new IllegalArgumentException("Java archive entry limit exceeded");
                }
                String path = file.getName();
                boolean classFile = path.endsWith(".class") && !path.startsWith("META-INF/") &&
                    !path.equals("module-info.class");
                ByteArrayOutputStream bytes = classFile ? new ByteArrayOutputStream() : null;
                for (int n = archive.read(buffer); n >= 0; n = archive.read(buffer)) {
                    if (n > remaining) {
                        throw new IllegalArgumentException("Java archive expansion limit exceeded");
                    }
                    remaining -= n;
                    if (bytes != null) {
                        bytes.write(buffer, 0, n);
                    }
                }
                if (classFile) {
                    String name = path.substring(0, path.length() - 6).replace('/', '.');
                    if (classes.putIfAbsent(name, bytes.toByteArray()) != null) {
                        throw new IllegalArgumentException("Duplicate class in Java archive");
                    }
                }
            }
        }
        if (classes.isEmpty()) {
            throw new IllegalArgumentException("Java archive contains no classes");
        }
    }

    @Override
    protected Class<?> findClass(String name) throws ClassNotFoundException {
        byte[] bytes = classes.get(name);
        if (bytes == null) {
            throw new ClassNotFoundException(name);
        }
        return defineClass(name, bytes, 0, bytes.length);
    }

    private static Object convert(Class<?> type, Object value) {
        if (!type.isPrimitive() && (value == null || type.isInstance(value))) {
            return value;
        }
        if (type == boolean.class && value instanceof Boolean) {
            return value;
        }
        if (type.isArray() && value instanceof Object[] items) {
            Class<?> element = type.getComponentType();
            Object array = Array.newInstance(element, items.length);
            for (int i = 0; i < items.length; ++i) {
                Array.set(array, i, convert(element, items[i]));
            }
            return array;
        }
        if (value instanceof Number number) {
            if (type == float.class || type == Float.class) {
                return number.floatValue();
            }
            if (type == double.class || type == Double.class) {
                return number.doubleValue();
            }
            if (value instanceof Long integer) {
                long n = integer;
                if (type == long.class || type == Long.class) {
                    return integer;
                }
                if ((type == int.class || type == Integer.class) && n >= Integer.MIN_VALUE && n <= Integer.MAX_VALUE) {
                    return (int)n;
                }
                if ((type == short.class || type == Short.class) && n >= Short.MIN_VALUE && n <= Short.MAX_VALUE) {
                    return (short)n;
                }
                if ((type == byte.class || type == Byte.class) && n >= Byte.MIN_VALUE && n <= Byte.MAX_VALUE) {
                    return (byte)n;
                }
                if ((type == char.class || type == Character.class) && n >= Character.MIN_VALUE &&
                        n <= Character.MAX_VALUE) {
                    return (char)n;
                }
            }
        }
        throw new IllegalArgumentException("Incompatible Java argument");
    }

    public Object invoke(String target, Object[] arguments) throws Throwable {
        int separator = target.indexOf('#');
        Class<?> type = entry;
        String method = target;
        if (separator >= 0) {
            String className = target.substring(0, separator);
            type = entry != null && entry.getName().equals(className) ? entry : loadClass(className);
            method = target.substring(separator + 1);
        }
        if (type == null || type.getClassLoader() != this || !Modifier.isPublic(type.getModifiers())) {
            throw new IllegalArgumentException("Java method must belong to a public class in the loaded artifact");
        }
        Method selected = null;
        Object[] converted = new Object[arguments.length];
        for (Method candidate : type.getDeclaredMethods()) {
            int access = candidate.getModifiers();
            if (!Modifier.isStatic(access) || !Modifier.isPublic(access) || Modifier.isNative(access) ||
                    !candidate.getName().equals(method) || candidate.getParameterCount() != arguments.length) {
                continue;
            }
            Class<?>[] parameters = candidate.getParameterTypes();
            Object[] values = new Object[arguments.length];
            try {
                for (int i = 0; i < values.length; ++i) {
                    values[i] = convert(parameters[i], arguments[i]);
                }
            } catch (IllegalArgumentException exception) {
                continue;
            }
            if (selected != null) {
                throw new IllegalArgumentException("Ambiguous exposed Java method");
            }
            selected = candidate;
            converted = values;
        }
        if (selected == null) {
            throw new NoSuchMethodException(target);
        }
        try {
            return selected.invoke(null, converted);
        } catch (InvocationTargetException exception) {
            throw exception.getCause();
        }
    }
}
