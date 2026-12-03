def _repository_hygiene_test(ctx):
    executable = ctx.actions.declare_file(ctx.label.name)
    ctx.actions.symlink(output = executable, target_file = ctx.file.script, is_executable = True)
    return DefaultInfo(executable = executable, runfiles = ctx.runfiles(files = [ctx.file.script] + ctx.files.data))

repository_hygiene_test = rule(
    implementation = _repository_hygiene_test,
    attrs = {
        "script": attr.label(allow_single_file = [".sh", ".py"], mandatory = True),
        "data": attr.label_list(allow_files = True),
    },
    test = True,
)
