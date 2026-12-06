# Contributing and support

Use [GitHub Issues](https://github.com/totalknowledge/sulfur/issues) for bugs and enhancement proposals. Include the Sulfur version, compiler, operating system, GPU and driver when relevant, and a reproducible command or minimal example. Describe the affected public API and the result you expected.

## Make a change

Build with Bazel and test the affected capability. Keep native subsystems modular and preserve the generic application workflow. For a new public operation, identify the owning subsystem and describe its ownership and lifecycle in the public declaration or guide.

```bash
bazel build --config=release //...
bazel test //...
```

For documentation changes, install Python Markdown, Pygments and Doxygen, then run `python3 website/build.py`. The generated site stays in the ignored `build-website/` directory. [Build prerequisites](technical-reference.html#building)

## Publish the SDK and site

In the repository’s Pages settings, select GitHub Actions as the publishing source. The website workflow builds and checks documentation changes on `main`. It can also be run manually.

Use `python3 tools/release/update_version.py major.YY.MMDD` to prepare a version. Publish from a `v<version>` tag whose checkout has the same `MODULE.bazel` version. The Linux SDK workflow verifies and uploads the raw archive and checksum to GitHub Releases, then refreshes the website’s download links. Manual Linux SDK runs produce workflow artifacts.

## Support development

If you find Sulfur useful, please consider supporting its development. Your contributions help fund continued development, documentation, testing, and new capabilities. Starring the repository, reporting issues, contributing code, and sharing the project are also greatly appreciated.

Sulfur is available under the [MIT license](https://github.com/totalknowledge/sulfur/blob/main/LICENSE).
