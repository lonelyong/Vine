# The vntest harness' own content: demo_plugin shows a document and a shading command, test_plugin is the probe the test
# suites drive through the real hosts. Both are product plugins by location - the product root above states the id - so
# neither repeats `PRODUCT vntest`.
add_subdirectory(demo_plugin)
add_subdirectory(test_plugin)
